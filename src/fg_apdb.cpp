// microSD is canonical; RAM list is a disposable 128-entry display cache.
// Two files: append-only fixed-size AP records and a persistent bucket index.
// Exact BSSID deduplication, without a fixed unique-AP ceiling.
#include "fg_apdb.h"
#include "fg_core.h"
#include "fg_touch.h"
#include <SD.h>
#include <SPI.h>
#include <cstring>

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
  ++st.newThisBoot;
  if(ap.openNetwork) ++st.openNewThisBoot;
  st.uniqueCommitted=entries;st.recordsCommitted=entries;
  if(entries==1 || entries%100==0)
    Serial.printf("[APDB] committed unique=%lu\n",(unsigned long)entries);
  return true;
}
}
namespace FGAPDB {
void begin(){lastRetry=millis()-BACKOFF_MS;initialized=false;}
Status status(){st.queueDrops=FGCore::snapshot().apPersistenceDrops;return st;}
void tick(){
  FGAccessPoint pending{};
  if(initialized && !FGCore::peekDiscoveredAP(pending))return;
  const uint32_t now=millis();
  if(!initialized && (uint32_t)(now-lastRetry)<BACKOFF_MS)return;
  lastRetry=now;
  if(!openCard()){++st.ioErrors;st.fault=true;initialized=false;return;}
  File db=SD.open(DATA,"r+");
  if(!db)db=SD.open(DATA,"w+");
  File idx=SD.open(INDEX,"r+");
  if(!idx)idx=SD.open(INDEX,"w+");
  bool good=db && idx;
  if(good && !initialized)good=initialize(db,idx);
  uint32_t processed=0;
  while(good && processed<8 && FGCore::peekDiscoveredAP(pending)) {
    good=commit(db,idx,pending);
    if(good){FGCore::consumeDiscoveredAP();++processed;}
  }
  if(db)db.close();if(idx)idx.close();closeCard();
  st.fault=!good;
  if(!good){++st.ioErrors;initialized=false;
    Serial.printf("[APDB] I/O error %lu; will retry\n",(unsigned long)st.ioErrors);
  }
}
}
