// microSD is canonical; RAM list is a disposable 128-entry display cache.
// Two files: append-only fixed-size AP records and a persistent bucket index.
// Exact BSSID deduplication, without a fixed unique-AP ceiling.
#include "fg_apdb.h"
#include "fg_core.h"
#include "fg_dualcore.h"
#include "fg_array_count.h"
#include "fg_touch.h"
#include <SD.h>
#include <SPI.h>
#include <cstring>
#include <cstdio>
#include <esp_heap_caps.h>
#if __has_include("fg_intel_local.h")
#include "fg_intel_local.h"
#endif
#ifndef FG_INTEL_AUTHORIZED_BSSID
#define FG_INTEL_AUTHORIZED_BSSID ""
#endif

namespace {
constexpr uint32_t MAGIC=0x4E415031UL; // NAP1
constexpr uint32_t BUCKETS=4096;
constexpr char DATA[]="/NEURO.APS";
constexpr char INDEX[]="/NEURO.IDX";
constexpr uint32_t BACKOFF_MS=10000;
struct Header { uint32_t magic, version, entries, reserved; };
struct __attribute__((packed)) Record {
  uint32_t previous;     // one-based offset/record-number, zero = no link
  uint8_t mac[6];
  int8_t rssi;
  uint8_t channel;
  char ssid[33];
};
static_assert(sizeof(Record)==45,"record layout");
FGAPDB::Status st{};
uint32_t lastRetry=0;
bool initialized=false;
uint32_t entries=0;
constexpr char INTEL[]="/NEURO.INT1";
constexpr uint32_t INTEL_RETRY_MS=1000;
constexpr size_t INTEL_QUEUE=16;
struct IntelPending { uint8_t mac[6]; uint8_t level; uint32_t since; };
IntelPending intelQueue[INTEL_QUEUE]={};
size_t intelCount=0;
uint32_t lastIntelTry=0;
uint8_t scopeMac[6]={};
bool gpsAllowed=false;
// One cursor per array worker: each Wi-Fi survey is committed once, even when
// two workers share a band (P5.2F).
GridCydRecords::Cursors<3> remote;
using RemoteCursor=GridCydRecords::Cursors<3>::Cursor;
uint32_t remoteProcessed=0;

uint32_t bucket(const uint8_t mac[6]) {
  uint32_t h=2166136261UL;
  for (int i=0;i<6;++i) { h^=mac[i]; h*=16777619UL; }
  return h%BUCKETS;
}
bool readAt(File& f, uint32_t offset, void* out, size_t n) {
  return f.seek(offset) && f.read((uint8_t*)out,n)==n;
}
bool writeAt(File& f, uint32_t offset,const void* data,size_t n) {
  return f.seek(offset) && f.write((const uint8_t*)data,n)==n;
}
bool openCard() {
  FGTouch::beginStorageBus();
  if (!SD.begin(5,FGTouch::storageSPI(),4000000)) {
    FGTouch::endStorageBus(); st.mounted=false;return false;
  }
  st.mounted=true;return true;
}
void closeCard(){SD.end();FGTouch::endStorageBus();}

bool initialize(File& db,File& idx) {
  Header h{};
  const uint32_t total = db.size()/sizeof(Record);
  if (db.size()%sizeof(Record)) return false; // corruption: preserve for recovery
  if (idx.size()!=sizeof(Header)+BUCKETS*sizeof(uint32_t) ||
      !readAt(idx,0,&h,sizeof(h)) || h.magic!=MAGIC || h.version!=1 ||
      h.entries!=total) {
    // Rebuild complete on-disk index from the authoritative append-only records.
    // This can take time on very large drives, but is deterministic and
    // uses constant RAM. An interrupted append is recovered here.
    idx.close();
    SD.remove(INDEX);
    idx=SD.open(INDEX,"w+");
    if(!idx)return false;
    h={MAGIC,1,0,0};
    if(idx.write((const uint8_t*)&h,sizeof(h))!=sizeof(h))return false;
    uint8_t zeros[256]={};
    for(size_t i=0;i<(BUCKETS*4)/sizeof(zeros);++i)
      if(idx.write(zeros,sizeof(zeros))!=sizeof(zeros))return false;
    idx.flush();
    for(uint32_t i=0;i<total;++i){
      Record r{};
      if(!readAt(db,i*sizeof(Record),&r,sizeof(r)))return false;
      const uint32_t off=sizeof(Header)+4*bucket(r.mac);
      uint32_t prior=0;
      if(!readAt(idx,off,&prior,4))return false;
      // Recompute chain links; valid records are never discarded.
      r.previous=prior;
      if(!writeAt(db,i*sizeof(Record),&r,sizeof(r)))return false;
      const uint32_t head=i+1;
      if(!writeAt(idx,off,&head,4))return false;
    }
    db.flush();
    h.entries=total;
    if(!writeAt(idx,0,&h,sizeof(h)))return false;
    idx.flush();
    Serial.printf("[APDB] rebuilt index: %lu records\n",(unsigned long)total);
  }
  entries=total; initialized=true; st.uniqueCommitted=entries;
  st.recordsCommitted=entries;
  return true;
}

// One encoded byte per stable, one-based AP record number. Missing tail
// bytes are implicit L0. Existing APS/IDX formats remain untouched.
bool loadIntel(File& f){
  uint32_t counts[5]={};
  const size_t size=f.size();
  if(size>entries)return false;
  if(size && !f.seek(0))return false;
  uint8_t block[256];
  size_t left=size;
  while(left){
    const size_t n=left<sizeof(block)?left:sizeof(block);
    if(f.read(block,n)!=n)return false;
    for(size_t i=0;i<n;++i){
      const uint8_t b=block[i];
      if(b==0)++counts[0];
      else if(b>=0xA1 && b<=0xA4)++counts[b-0xA0];
      else return false; // preserve invalid file, never silently reset
    }
    left-=n;
  }
  counts[0]+=entries-size;
  memcpy(st.intelLevels,counts,sizeof(counts));
  st.intelReady=true;st.intelFault=false;
  return true;
}
bool findRecord(File& db,File& idx,const uint8_t mac[6],uint32_t& cursor){
  if(!readAt(idx,sizeof(Header)+4*bucket(mac),&cursor,4))return false;
  uint32_t hops=0;
  while(cursor){
    if(cursor>entries || ++hops>entries)return false;
    Record r{};
    if(!readAt(db,(cursor-1)*sizeof(Record),&r,sizeof(r)))return false;
    if(!memcmp(r.mac,mac,6))return true;
    cursor=r.previous;
  }
  return true;
}
bool promoteIntel(File& f,uint32_t record,uint8_t level){
  if(!record || record>entries || level<1 || level>4)return false;
  const uint32_t off=record-1;
  uint8_t old=0;
  if(off<f.size()){
    if(!readAt(f,off,&old,1))return false;
    if(old && (old<0xA1 || old>0xA4))return false;
  }
  const uint8_t oldLevel=old?old-0xA0:0;
  if(oldLevel>=level)return true;
  if(!st.intelLevels[oldLevel])return false;
  if(off>=f.size()){
    size_t gap=off-f.size();
    uint8_t zeros[256]={};
    if(!f.seek(f.size()))return false;
    while(gap){
      const size_t n=gap<sizeof(zeros)?gap:sizeof(zeros);
      if(f.write(zeros,n)!=n)return false;
      gap-=n;
    }
  }
  const uint8_t encoded=0xA0+level;
  if(!writeAt(f,off,&encoded,1))return false;
  f.flush();
  uint8_t check=0;
  if(!readAt(f,off,&check,1) || check!=encoded)return false;
  --st.intelLevels[oldLevel];++st.intelLevels[level];
  return true;
}
void serviceIntel(File& db,File& idx,uint32_t now){
  lastIntelTry=now;
  const bool exists=SD.exists(INTEL);
  File f=SD.open(INTEL,exists?"r+":"w+");
  bool good=bool(f);
  if(good && !st.intelReady)good=loadIntel(f);
  if(good){
    size_t i=0;
    while(i<intelCount){
      uint32_t record=0;
      if(!findRecord(db,idx,intelQueue[i].mac,record)){good=false;break;}
      if(!record && uint32_t(now-intelQueue[i].since)<30000UL){++i;continue;}
      if(record && !promoteIntel(f,record,intelQueue[i].level)){good=false;break;}
      if(!record)++st.intelDrops;
      for(size_t j=i+1;j<intelCount;++j)intelQueue[j-1]=intelQueue[j];
      --intelCount;
    }
  }
  if(f)f.close();
  if(!good){st.intelReady=false;st.intelFault=true;Serial.println("[APINTEL] metadata unavailable; existing AP records retained");}
}
bool commit(File& db,File& idx,const FGAccessPoint& ap) {
  const uint32_t off=sizeof(Header)+4*bucket(ap.bssid);
  uint32_t head=0;
  if(!readAt(idx,off,&head,4))return false;
  // Exact matching BSSID, with bucket chaining on the SD card.
  uint32_t cursor=head;
  uint32_t hops=0;
  while(cursor) {
    if(cursor>entries || ++hops>entries) return false;
    Record r{};
    if(!readAt(db,(cursor-1)*sizeof(Record),&r,sizeof(r)))return false;
    if(memcmp(r.mac,ap.bssid,6)==0) return true; // already persisted
    cursor=r.previous;
  }
  if(entries==UINT32_MAX || db.size()!=entries*sizeof(Record))return false;
  Record record{};
  record.previous=head;
  memcpy(record.mac,ap.bssid,6);
  record.rssi=ap.rssi;record.channel=ap.channel;
  strncpy(record.ssid,ap.ssid,sizeof(record.ssid)-1);
  if(!db.seek(db.size()) || db.write((const uint8_t*)&record,sizeof(record))!=sizeof(record))return false;
  db.flush(); // data before index: recovery rebuilds a dangling tail
  const uint32_t newHead=entries+1;
  if(!writeAt(idx,off,&newHead,4))return false;
  Header h{MAGIC,1,newHead,0};
  if(!writeAt(idx,0,&h,sizeof(h)))return false;
  idx.flush();
  entries=newHead;
  if(st.intelReady)++st.intelLevels[0];
  ++st.newThisBoot;
  if(ap.openNetwork) ++st.openNewThisBoot;
  st.uniqueCommitted=entries;st.recordsCommitted=entries;
  if(entries==1 || entries%100==0)
    Serial.printf("[APDB] committed unique=%lu\n",(unsigned long)entries);
  return true;
}
}
namespace FGAPDB {
void begin(){
  lastRetry=millis()-BACKOFF_MS;initialized=false;st.intelReady=false;intelCount=0;lastIntelTry=millis()-INTEL_RETRY_MS;
  unsigned v[6]={};char extra=0;
  const char* scope=FG_INTEL_AUTHORIZED_BSSID;
  st.intelScopeConfigured=strlen(scope)==17 &&
    sscanf(scope,"%2x:%2x:%2x:%2x:%2x:%2x%c",&v[0],&v[1],&v[2],&v[3],&v[4],&v[5],&extra)==6;
  uint8_t nonzero=0;
  for(unsigned i=0;i<6;++i){scopeMac[i]=(uint8_t)v[i];nonzero|=scopeMac[i];}
  st.intelScopeConfigured=st.intelScopeConfigured && nonzero && !(scopeMac[0]&1);
  Serial.println(st.intelScopeConfigured?"[APINTEL] authorized test AP configured":"[APINTEL] AP discovery only; capture scope not configured");
}
bool intelAuthorized(const uint8_t bssid[6]){
  return st.intelScopeConfigured && bssid && !memcmp(bssid,scopeMac,6);
}
void setGpsLoggingAllowed(bool allowed){gpsAllowed=allowed;if(!allowed){st.intelDrops+=intelCount;intelCount=0;}}
void observeIntel(const uint8_t bssid[6],uint8_t level){
  if(!gpsAllowed)return;
  if(level<1 || level>4 || !intelAuthorized(bssid))return;
  for(size_t i=0;i<intelCount;++i){
    if(!memcmp(intelQueue[i].mac,bssid,6)){
      if(level>intelQueue[i].level)intelQueue[i].level=level;
      return;
    }
  }
  if(intelCount==INTEL_QUEUE){++st.intelDrops;return;}
  IntelPending& p=intelQueue[intelCount++];
  memcpy(p.mac,bssid,6);p.level=level;p.since=millis();
}
bool browse(uint32_t offset,BrowserRow* out,size_t capacity,size_t& count,uint32_t& total){
  count=0;total=entries;
  if(!initialized || !st.intelReady || !out || capacity>32)return false;
  if(!openCard())return false;
  File db=SD.open(DATA,FILE_READ);
  File intel=SD.open(INTEL,FILE_READ);
  bool good=db && intel && db.size()==entries*sizeof(Record);
  while(good && count<capacity && offset<entries){
    Record r{};
    good=readAt(db,offset*sizeof(Record),&r,sizeof(r));
    uint8_t level=0;
    if(good && offset<intel.size()){
      good=readAt(intel,offset,&level,1) && (level==0 || (level>=0xA1 && level<=0xA4));
    }
    if(!good)break;
    auto& row=out[count++];
    memcpy(row.ssid,r.ssid,33);row.ssid[32]=0;
    memcpy(row.bssid,r.mac,6);row.rssi=r.rssi;row.channel=r.channel;
    row.level=level?level-0xA0:0;
    ++offset;
  }
  if(db)db.close();
  if(intel)intel.close();
  closeCard();
  return good;
}
Status status(){st.queueDrops=FGCore::snapshot().apPersistenceDrops;return st;}
void tick(){
  FGAccessPoint pending{};
  const uint32_t now=millis();
  const bool intelDue=(!st.intelReady || intelCount) && uint32_t(now-lastIntelTry)>=INTEL_RETRY_MS;
  GridCydRecords::Snapshot snapshots[3];RemoteCursor* cursors[3]={};bool remoteDue=false;
  const unsigned remoteCount=FGArrayRecords::entries(3,snapshots,3);
  for(unsigned i=0;i<remoteCount;++i){cursors[i]=remote.at(snapshots[i],snapshots,remoteCount);remoteDue|=remote.pending(cursors[i],snapshots[i]);}
  // The canonical AP inventory stores no coordinates.
  if(initialized && !FGCore::peekDiscoveredAP(pending) && !intelDue&&!remoteDue)return;
  if(!initialized && (uint32_t)(now-lastRetry)<BACKOFF_MS)return;
  lastRetry=now;
  const unsigned beforeMount=remoteDue?(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT):0;
  if(!openCard()){++st.ioErrors;st.fault=true;initialized=false;st.intelReady=false;return;}
  const unsigned mounted=remoteDue?(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT):0;
  File db=SD.open(DATA,"r+");
  if(!db)db=SD.open(DATA,"w+");
  File idx=SD.open(INDEX,"r+");
  if(!idx)idx=SD.open(INDEX,"w+");
  bool good=db && idx;
  if(good && !initialized){st.intelReady=false;good=initialize(db,idx);}
  uint32_t processed=0;
  while(good && processed<8 && FGCore::peekDiscoveredAP(pending)) {
    good=commit(db,idx,pending);
    if(good){FGCore::consumeDiscoveredAP();++processed;}
  }
  if(remoteDue){
    for(unsigned i=0;i<remoteCount&&good;++i){
      const auto& s=snapshots[i];RemoteCursor* cursor=cursors[i];
      if(!remote.pending(cursor,s))continue;
      for(unsigned budget=0;good&&budget<4&&remote.pending(cursor,s);++budget){
        uint8_t raw[FGArrayRecords::RecordBytes];if(!FGArrayRecords::entryRecord(s,cursor->offset,raw))break;
        DualAP ap{};memcpy(&ap,raw,sizeof(ap));
        FGAccessPoint seen{};memcpy(seen.bssid,ap.bssid,6);memcpy(seen.ssid,ap.ssid,33);
        seen.rssi=ap.rssi;seen.channel=ap.channel;
        good=commit(db,idx,seen);if(good){++cursor->offset;++remoteProcessed;}
      }
      if(good&&cursor->offset==s.count)Serial.printf("[ARRAY APDB] worker=%08lX role=%u processed=%u cumulative=%lu (BSSID deduplicated)\n",
        (unsigned long)(s.worker&0xffffffffULL),(unsigned)s.role,cursor->offset,(unsigned long)remoteProcessed);
    }
  }
  if(good && ((!st.intelReady && intelDue) || (intelCount && intelDue)))serviceIntel(db,idx,now);
  const unsigned filesOpen=remoteDue?(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT):0;
  if(db)db.close();if(idx)idx.close();closeCard();
  if(remoteDue)Serial.printf("[ARRAY APDB HEAP] before=%u mounted=%u files_open=%u released=%u transfer_busy=%u\n",
    beforeMount,mounted,filesOpen,(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),(unsigned)FGDualCore::transferBusy());
  st.fault=!good;
  if(!good){++st.ioErrors;initialized=false;st.intelReady=false;
    Serial.printf("[APDB] I/O error %lu; will retry\n",(unsigned long)st.ioErrors);
  }
}
}
