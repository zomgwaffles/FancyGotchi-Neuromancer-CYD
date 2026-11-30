#include "fg_runintel.h"
#include "fg_dualcore.h"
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
struct Key { uint8_t bytes[7]; };
struct Store {const char* data;const char* index;uint32_t count;bool ready;};
Store wifi{"/RUNWIFI.DAT","/RUNWIFI.IDX",0,false};
Store ble{"/RUNBLE.DAT","/RUNBLE.IDX",0,false};
Store allBLE{"/NEUROBLE.DAT","/NEUROBLE.IDX",0,false};
FGRunIntel::Status st{};
QueueHandle_t wq=nullptr,bq=nullptr;
std::atomic<bool> active{false};
bool suspended=false;
std::atomic<uint32_t> drops{0};
uint32_t lastTick=0,runEpoch=0;
uint32_t runStarted=0,remoteEpoch=0,remoteSeq=0;
uint16_t remoteOffset=0;
bool remoteSeen=false;
// Temporary UI-validation build: leave BLE controller and on-card BLE stores untouched.
constexpr bool BLE_ENABLED=false;
bool lifetimeLoaded=false;
bool bleAttempted=false;
constexpr uint32_t BLE_GUARD=0xB1E1A17UL;
RTC_NOINIT_ATTR uint32_t bleInitGuard;
bool bleQuarantined=false;
bool mount(){FGTouch::beginStorageBus();if(SD.begin(5,FGTouch::storageSPI(),4000000))return true;FGTouch::endStorageBus();++st.errors;return false;}
void unmount(){SD.end();FGTouch::endStorageBus();}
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
void begin(){
  wq=xQueueCreate(128,sizeof(Key));if(BLE_ENABLED)bq=xQueueCreate(96,sizeof(Key));
  if(!wq||(BLE_ENABLED&&!bq))++st.errors;
  const auto reason=esp_reset_reason();
  bleQuarantined=(bleInitGuard==BLE_GUARD && reason!=ESP_RST_POWERON);
  if(bleQuarantined)Serial.println("[RUNINTEL] Previous BLE initialization interrupted; BLE quarantined until cold power cycle");
  else bleInitGuard=0;
  heapReport(BLE_ENABLED?"boot: BLE deferred":"boot: BLE disabled for UI validation");
}
bool start(){
  if(!wq||!mount())return false;
  bool ok=init(wifi,true);
  bool bleStoreOK=BLE_ENABLED&&bq&&init(ble,true);
  if(BLE_ENABLED&&!bleStoreOK)++st.errors;
  unmount();
  if(!ok){++st.errors;return false;}
  xQueueReset(wq);if(bq)xQueueReset(bq);drops=0;st.wifi=st.ble=0;st.bleReady=false;
  runStarted=millis();remoteSeen=false;remoteOffset=0;
  suspended=false;if(++runEpoch==0)++runEpoch;active=true;
  if(bleStoreOK)startBLE();
  if(!BLE_ENABLED)Serial.println("[RUNINTEL] BLE disabled for UI validation; WiFi-only run");
  return true;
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
  // A complete remote scan must fit within the current run, not predate it.
  const auto remote=FGDualCore::surveyStatus();
  if(remote.fresh&&(!remoteSeen||remote.epoch!=remoteEpoch||remote.seq!=remoteSeq)){
    remoteSeen=true;remoteEpoch=remote.epoch;remoteSeq=remote.seq;remoteOffset=0;
  }
  const bool remoteDue=remote.fresh&&remoteOffset<remote.count&&
    uint32_t(now-runStarted)>=remote.ageMs+remote.durationMs;
  if(!remoteDue&&!uxQueueMessagesWaiting(wq)&&(!bq||!uxQueueMessagesWaiting(bq)))return;
  if(!mount())return;
  const bool localOK=drain(wq,wifi,false,24);
  if(localOK&&remoteDue){
    for(uint8_t budget=0;budget<4&&remoteOffset<remote.count;++budget){
      DualAP ap{};
      if(!FGDualCore::surveyRecord(remoteEpoch,remoteSeq,remoteOffset,ap))break;
      Key k{};memcpy(k.bytes,ap.bssid,6);
      if(!add(wifi,k)){++st.errors;break;}
      ++remoteOffset;
    }
    if(remoteOffset==remote.count)
      Serial.printf("[C5 RUN] survey=%lu processed=%u total=%lu\n",(unsigned long)remoteSeq,remoteOffset,(unsigned long)wifi.count);
  }
  if(bq&&st.bleReady)drain(bq,ble,true,16);unmount();
  st.wifi=wifi.count;st.ble=ble.count;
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
  if(BLE_ENABLED)startBLE();
}
void stop(){
  if(suspended){suspended=false;active=false;return;}
  active=false;if(scanner&&scanner->isScanning())scanner->stop();
  if(wq&&(uxQueueMessagesWaiting(wq)||(bq&&uxQueueMessagesWaiting(bq)))){
    if(mount()){drain(wq,wifi,false,128);if(bq&&st.bleReady)drain(bq,ble,true,96);unmount();}
    drops+=uxQueueMessagesWaiting(wq)+(bq?uxQueueMessagesWaiting(bq):0);
    xQueueReset(wq);if(bq)xQueueReset(bq);
  }
  st.wifi=wifi.count;st.ble=ble.count;
  if(allBLE.ready){st.lifetimeBLE=allBLE.count;st.lifetimeKnown=true;lifetimeLoaded=true;}st.drops=drops.load();
  Serial.printf("[RUNINTEL] WIFI=%lu BLE=%lu drops=%lu errors=%lu\n",(unsigned long)st.wifi,(unsigned long)st.ble,(unsigned long)st.drops,(unsigned long)st.errors);
}
Status status(){return st;}
}
