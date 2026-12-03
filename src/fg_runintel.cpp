#include "fg_runintel.h"
#include "fg_dualcore.h"
#include "fg_array_count.h"
#include "fg_wardrive.h"
#include <new>
#include "fg_touch.h"
#include <SD.h>
#include <SPI.h>
#include <NimBLEDevice.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <cstring>
#include <atomic>
#include <esp_heap_caps.h>
#include <esp_attr.h>
#include <esp_system.h>

namespace {
// Exact on-card hash chains. No fixed unique-device limit or Bloom false positives.
constexpr uint32_t N=4096;
struct __attribute__((packed)) Entry { uint32_t next; uint8_t key[7]; };
using Key=FGArrayCount::Key;
struct Store {const char* data;const char* index;uint32_t count;bool ready;};
Store wifi{"/RUNWIFI.DAT","/RUNWIFI.IDX",0,false};
Store ble{"/RUNBLE.DAT","/RUNBLE.IDX",0,false};
Store allBLE{"/OWNBLE.DAT","/OWNBLE.IDX",0,false};
FGRunIntel::Status st{};
QueueHandle_t wq=nullptr,bq=nullptr;
std::atomic<bool> active{false};
bool suspended=false;
std::atomic<uint32_t> drops{0};
uint32_t lastTick=0,runEpoch=0;
// One cursor per array worker (P5.2F): each survey is counted once.
GridCydRecords::Cursors<3> remote;
using RemoteCursor=GridCydRecords::Cursors<3>::Cursor;
uint32_t remoteWindowStart=0;
bool remoteWindow=false;
constexpr size_t BLE_CAP=512, OWN_CAP=16;
Key* runBLE=nullptr;
size_t runBLECount=0,ownedCount=0;
Key owned[OWN_CAP];
// Temporary UI-validation build: leave BLE controller and on-card BLE stores untouched.
constexpr bool BLE_ENABLED=false;
bool lifetimeLoaded=false;
bool bleAttempted=false;
constexpr uint32_t BLE_GUARD=0xB1E1A17UL;
RTC_NOINIT_ATTR uint32_t bleInitGuard;
bool bleQuarantined=false;
bool mount(){FGTouch::beginStorageBus();if(SD.begin(5,FGTouch::storageSPI(),4000000))return true;FGTouch::endStorageBus();++st.errors;return false;}
void unmount(){SD.end();FGTouch::endStorageBus();}
// Shared enrollment parser; callers hold the SD bus. Recover interrupted rename.
constexpr const char* ownPath="/BLEOWN.TXT";
constexpr const char* ownTemp="/BLEOWN.NEW";
constexpr const char* ownBackup="/BLEOWN.BAK";
bool readOwnedFile(const char* path,Key* out,size_t& count){
 count=0;if(!SD.exists(path))return true;
 File f=SD.open(path,FILE_READ);if(!f)return false;
 char line[20]={};size_t n=0;bool good=true;
 auto finish=[&](){if(!n)return true;line[n]=0;Key k{};if(!FGArrayCount::parseOwned(line,k))return false;n=0;return FGArrayCount::insert(out,OWN_CAP,count,k)!=0;};
 while(f.available()&&good){int c=f.read();if(c<0){good=false;break;}if(c=='\r')continue;if(c=='\n'){good=finish();continue;}if(n>=19){good=false;break;}line[n++]=(char)c;}
 if(good)good=finish();f.close();if(!good)count=0;return good;
}
bool recoverOwned(){return SD.exists(ownPath)||!SD.exists(ownBackup)||SD.rename(ownBackup,ownPath);}
bool readOwnedMounted(Key* out,size_t& count){count=0;return recoverOwned()&&readOwnedFile(ownPath,out,count);}
bool writeOwnedMounted(const Key* list,size_t count){
 if(SD.exists(ownTemp)&&!SD.remove(ownTemp))return false;
 File f=SD.open(ownTemp,FILE_WRITE);if(!f)return false;
 bool ok=true;for(size_t i=0;i<count&&ok;++i){char line[20];FGGhostEnroll::line(list[i],line);ok=f.write((const uint8_t*)line,19)==19&&f.write((uint8_t)'\n')==1;}
 f.flush();f.close();Key check[OWN_CAP]{};size_t n=0;
 if(!ok||!readOwnedFile(ownTemp,check,n)||n!=count)return false;
 for(size_t i=0;i<n;++i)if(memcmp(check[i].bytes,list[i].bytes,7))return false;
 if(SD.exists(ownBackup)&&!SD.remove(ownBackup))return false;
 const bool had=SD.exists(ownPath);
 if(had&&!SD.rename(ownPath,ownBackup))return false;
 if(!SD.rename(ownTemp,ownPath)){if(had)SD.rename(ownBackup,ownPath);return false;}
 if(had)SD.remove(ownBackup);return true;
}
void loadOwned(){
 if(!readOwnedMounted(owned,ownedCount)){ownedCount=0;++st.errors;Serial.println("[ARRAY BLE] enrollment read failed");}
 Serial.printf("[ARRAY BLE] enrolled=%u\n",(unsigned)ownedCount);
}
void clearRunBLE(){delete[] runBLE;runBLE=nullptr;runBLECount=0;}
void resetRemote(){remote.clear();remoteWindow=false;}
uint32_t hash(const uint8_t* key){uint32_t h=2166136261UL;for(int i=0;i<7;++i){h^=key[i];h*=16777619UL;}return h%N;}
bool readAt(File& f,uint32_t off,void* p,size_t n){return f.seek(off)&&f.read((uint8_t*)p,n)==n;}
bool writeAt(File& f,uint32_t off,const void* p,size_t n){return f.seek(off)&&f.write((const uint8_t*)p,n)==n;}
// Rebuild index from authoritative records after interruption, once per boot.
bool init(Store& s,bool reset){
  s.ready=false;
  if(reset){SD.remove(s.data);SD.remove(s.index);if(SD.exists(s.data)||SD.exists(s.index))return false;}
  File d=SD.open(s.data,"r+");if(!d)d=SD.open(s.data,"w+");if(!d)return false;
  if(d.size()%sizeof(Entry)){d.close();return false;}
  s.count=d.size()/sizeof(Entry);
  File idx=SD.open(s.index,"w+");if(!idx){d.close();return false;}
  uint8_t zeros[256]={};
  bool ok=true;for(uint32_t i=0;i<N*4/sizeof(zeros)&&ok;++i)ok=idx.write(zeros,sizeof(zeros))==sizeof(zeros);
  for(uint32_t i=0;i<s.count&&ok;++i){
    Entry e{};uint32_t head=0,number=i+1;
    ok=readAt(d,i*sizeof(Entry),&e,sizeof(e));
    if(ok){const uint32_t off=4*hash(e.key);ok=readAt(idx,off,&head,4);e.next=head;
      if(ok)ok=writeAt(d,i*sizeof(Entry),&e,sizeof(e))&&writeAt(idx,off,&number,4);}
  }
  d.flush();idx.flush();d.close();idx.close();s.ready=ok;return ok;
}
// 0 failure, 1 already known, 2 new and saved.
int add(Store& s,const Key& key){
  if(!s.ready && !init(s,false))return 0;
  File d=SD.open(s.data,"r+"),idx=SD.open(s.index,"r+");
  if(!d||!idx){if(d)d.close();if(idx)idx.close();s.ready=false;return 0;}
  uint32_t head=0,off=4*hash(key.bytes),cursor=0,hops=0;
  bool ok=readAt(idx,off,&head,4);cursor=head;int result=0;
  while(ok&&cursor){
    Entry e{};if(cursor>s.count||++hops>s.count||!readAt(d,(cursor-1)*sizeof(Entry),&e,sizeof(e))){ok=false;break;}
    if(!memcmp(e.key,key.bytes,7)){result=1;break;}cursor=e.next;
  }
  if(ok&&!result){
    Entry e{};e.next=head;memcpy(e.key,key.bytes,7);uint32_t next=s.count+1;
    ok=d.size()==s.count*sizeof(Entry)&&d.seek(d.size())&&d.write((uint8_t*)&e,sizeof(e))==sizeof(e);
    if(ok){d.flush();ok=writeAt(idx,off,&next,4);idx.flush();}
    if(ok){s.count=next;result=2;}
  }
  d.close();idx.close();if(!ok)s.ready=false;return ok?result:0;
}
class Advertisements:public NimBLEScanCallbacks {
  void onResult(const NimBLEAdvertisedDevice* d) override {
    if(!active.load()||!bq)return;
    Key k{};auto address=d->getAddress();memcpy(k.bytes,address.getBase()->val,6);k.bytes[6]=address.getType();
    if(xQueueSend(bq,&k,0)!=pdTRUE)++drops;
  }
} callback;
NimBLEScan* scanner=nullptr;

void heapReport(const char* stage){
  Serial.printf("[RUNINTEL] %s internal_free=%u largest=%u min_free=%u\n",stage,
    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
    (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
    (unsigned)ESP.getMinFreeHeap());
  Serial.flush();
}
// Reading the record count requires no index rebuild and no SD writes.
void loadLifetimeCount(){
  if(lifetimeLoaded)return;
  if(!mount())return;
  if(!SD.exists(allBLE.data)){st.lifetimeBLE=0;st.lifetimeKnown=true;lifetimeLoaded=true;}
  else {
    File d=SD.open(allBLE.data,FILE_READ);
    if(d){if(d.size()%sizeof(Entry)==0){st.lifetimeBLE=d.size()/sizeof(Entry);allBLE.count=st.lifetimeBLE;st.lifetimeKnown=true;lifetimeLoaded=true;}else ++st.errors;d.close();}
    else ++st.errors;
  }
  unmount();
}
// Keep the BLE controller out of setup(). A failed attempt must not cause a boot loop.
void startBLE(){
  if(!BLE_ENABLED)return;
  if(bleQuarantined){Serial.println("[RUNINTEL] BLE quarantined after interrupted initialization; WiFi-only run");return;}
  if(!bq){++st.errors;return;}
  if(!scanner){
    if(bleAttempted)return;
    heapReport("before BLE init");
    if(heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)<64*1024 ||
       heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)<24*1024){
      Serial.println("[RUNINTEL] BLE skipped: conservative internal heap guard; WiFi-only run");++st.errors;return;
    }
    bleAttempted=true;bleInitGuard=BLE_GUARD;
    Serial.println("[RUNINTEL] NimBLE init begin");Serial.flush();
    if(!NimBLEDevice::init("")){++st.errors;bleInitGuard=0;return;}
    heapReport("after BLE init");
    scanner=NimBLEDevice::getScan();
    if(scanner){scanner->setActiveScan(false);scanner->setInterval(100);scanner->setWindow(30);
      scanner->setScanCallbacks(&callback,false);scanner->setMaxResults(0);}
    bleInitGuard=0;
  }
  if(scanner){
    bleInitGuard=BLE_GUARD;
    scanner->clearResults();
    st.bleReady=scanner->start(0,false,true);
    bleInitGuard=0;
    if(!st.bleReady)++st.errors;
    heapReport(st.bleReady?"passive BLE scan started":"BLE scan start failed");
  }
}
bool drain(QueueHandle_t q,Store& s,bool bluetooth,unsigned limit){
  Key k{};for(unsigned i=0;i<limit&&xQueuePeek(q,&k,0)==pdTRUE;++i){
    if(bluetooth&&!add(allBLE,k)){++st.errors;return false;}
    if(!add(s,k)){++st.errors;return false;}
    xQueueReceive(q,&k,0);
  }return true;
}
}
namespace FGRunIntel {
bool readOwned(Key* out,size_t& count){
 count=0;if(!out||active.load()||suspended||!mount())return false;
 const bool ok=readOwnedMounted(out,count);unmount();return ok;
}
bool changeOwned(const Key& key,bool add,Key* out,size_t& count){
 count=0;if(!out||active.load()||suspended||!mount())return false;
 Key candidate[OWN_CAP]{};size_t n=0;bool ok=readOwnedMounted(candidate,n);
 if(ok){const int result=FGGhostEnroll::change(candidate,n,key,add);ok=result&&(result==1||writeOwnedMounted(candidate,n));}
 unmount();if(ok){memcpy(out,candidate,n*sizeof(Key));count=n;Serial.printf("[GHOST ENROLL] saved=%u\n",(unsigned)n);}return ok;
}
void begin(){
  wq=xQueueCreate(128,sizeof(Key));if(BLE_ENABLED)bq=xQueueCreate(96,sizeof(Key));
  if(!wq||(BLE_ENABLED&&!bq))++st.errors;
  const auto reason=esp_reset_reason();
  bleQuarantined=(bleInitGuard==BLE_GUARD && reason!=ESP_RST_POWERON);
  if(bleQuarantined)Serial.println("[RUNINTEL] Previous BLE initialization interrupted; BLE quarantined until cold power cycle");
  else bleInitGuard=0;
  heapReport("boot: array BLE / local BLE disabled");
}
bool start(){
  if(!wq||!mount())return false;
  bool ok=init(wifi,true);loadOwned();unmount();
  if(!ok){++st.errors;return false;}
  xQueueReset(wq);if(bq)xQueueReset(bq);drops=0;st.wifi=st.ble=0;st.bleReady=false;st.bleLimited=false;
  clearRunBLE();resetRemote();
  const size_t bytes=BLE_CAP*sizeof(Key);
  if(heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)>=bytes+32768&&heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)>=bytes+2048)
    runBLE=new(std::nothrow) Key[BLE_CAP];
  if(!runBLE){++st.errors;Serial.println("[ARRAY BLE] low heap; run BLE count unavailable");}
  suspended=false;if(++runEpoch==0)++runEpoch;active=true;
  Serial.println("[RUNINTEL] array RF run started; no local BLE scan");return true;
}
uint32_t epoch(){return active.load()?runEpoch:0;}
bool observeWiFi(const uint8_t* mac){
  if(!active.load()||!wq)return false;Key k{};memcpy(k.bytes,mac,6);
  if(xQueueSend(wq,&k,0)!=pdTRUE){++drops;return false;}return true;
}
void tick(){
  uint32_t now=millis();
  if(!lifetimeLoaded && (uint32_t)(now-lastTick)>=5000){lastTick=now;loadLifetimeCount();}
  if(!active.load())return;
  if((uint32_t)(now-lastTick)<250)return;lastTick=now;
  const auto run=FGWardrive::status();
  const bool allowed=run.logging&&!run.suspended&&run.gpsLoggingAllowed;
  if(!allowed)remoteWindow=false;
  else if(!remoteWindow){remoteWindow=true;remoteWindowStart=now;}
  GridCydRecords::Snapshot snapshots[3];RemoteCursor* cursors[3]={};bool due[3]={};bool any=false;
  const unsigned remoteCount=FGArrayRecords::entries(7,snapshots,3);
  for(unsigned i=0;i<remoteCount;++i){
    const auto& s=snapshots[i];RemoteCursor* cursor=cursors[i]=remote.at(s,snapshots,remoteCount);
    if(!cursor)continue;
    // Age is bridge completion age, NOT the time individual packets were heard.
    if(!allowed||s.ageMs>=(uint32_t)(now-remoteWindowStart)){cursor->offset=s.count;continue;}
    const bool isBle=s.role==3;
    due[i]=remote.pending(cursor,s)&&(!isBle||runBLE);
    if(isBle&&runBLE&&!s.count)st.bleReady=true;
    any|=due[i];
  }
  if(!any&&!uxQueueMessagesWaiting(wq))return;
  if(!mount())return;
  const bool localOK=drain(wq,wifi,false,24);
  if(localOK){
    for(unsigned i=0;i<remoteCount;++i){
      if(!due[i])continue;
      const auto& s=snapshots[i];RemoteCursor* cursor=cursors[i];const bool isBle=s.role==3;
      for(unsigned budget=0;budget<8&&remote.pending(cursor,s);++budget){
        uint8_t raw[FGArrayRecords::RecordBytes];if(!FGArrayRecords::entryRecord(s,cursor->offset,raw))break;
        Key k{};memcpy(k.bytes,raw,isBle?7:6);
        if(!isBle){if(!add(wifi,k)){++st.errors;break;}}
        else{
          st.bleReady=true;
          const int result=FGArrayCount::insert(runBLE,BLE_CAP,runBLECount,k);
          if(!result&&!st.bleLimited){st.bleLimited=true;Serial.println("[ARRAY BLE] count limit reached; lower bound only");}
          if(FGArrayCount::contains(owned,ownedCount,k)&&!add(allBLE,k)){++st.errors;break;}
        }
        ++cursor->offset;
      }
      if(cursor->offset==s.count)Serial.printf("[ARRAY RUN] worker=%08lX role=%u processed=%u WIFI=%lu BLE=%u limited=%u\n",
        (unsigned long)(s.worker&0xffffffffULL),(unsigned)s.role,cursor->offset,(unsigned long)wifi.count,(unsigned)runBLECount,st.bleLimited);
    }
  }
  unmount();st.wifi=wifi.count;st.ble=runBLECount;
  if(allBLE.ready){st.lifetimeBLE=allBLE.count;st.lifetimeKnown=true;lifetimeLoaded=true;}st.drops=drops.load();
}
void suspend(){
  if(!active.load())return;
  active=false;suspended=true;
  if(scanner&&scanner->isScanning())scanner->stop();
  if(wq){drops+=uxQueueMessagesWaiting(wq);xQueueReset(wq);}
  if(bq){drops+=uxQueueMessagesWaiting(bq);xQueueReset(bq);}
  st.drops=drops.load();
}
void resume(){
  if(!suspended)return;
  suspended=false;if(++runEpoch==0)++runEpoch;active=true;
  remoteWindow=false;
}
void stop(){
  if(!active.load()&&!suspended)return;
  if(suspended){suspended=false;active=false;clearRunBLE();resetRemote();return;}
  active=false;if(scanner&&scanner->isScanning())scanner->stop();
  if(wq&&uxQueueMessagesWaiting(wq)){
    if(mount()){drain(wq,wifi,false,128);unmount();}
    drops+=uxQueueMessagesWaiting(wq);xQueueReset(wq);
  }
  st.wifi=wifi.count;st.ble=runBLECount;
  if(allBLE.ready){st.lifetimeBLE=allBLE.count;st.lifetimeKnown=true;lifetimeLoaded=true;}st.drops=drops.load();
  Serial.printf("[RUNINTEL] WIFI=%lu BLE=%lu limited=%u drops=%lu errors=%lu\n",(unsigned long)st.wifi,(unsigned long)st.ble,st.bleLimited,(unsigned long)st.drops,(unsigned long)st.errors);
  clearRunBLE();resetRemote();
}
Status status(){return st;}
}
