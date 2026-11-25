#include "fg_runintel.h"
#include "fg_touch.h"
#include <SD.h>
#include <SPI.h>
#include <NimBLEDevice.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <cstring>
#include <atomic>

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
std::atomic<uint32_t> drops{0};
uint32_t lastTick=0,runEpoch=0;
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
class Advertisements:public NimBLEAdvertisedDeviceCallbacks {
  void onResult(NimBLEAdvertisedDevice* d) override {
    if(!active.load()||!bq)return;
    Key k{};auto address=d->getAddress();memcpy(k.bytes,address.getNative(),6);k.bytes[6]=address.getType();
    if(xQueueSend(bq,&k,0)!=pdTRUE)++drops;
  }
} callback;
NimBLEScan* scanner=nullptr;
void scanEnded(NimBLEScanResults) {}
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
  wq=xQueueCreate(128,sizeof(Key));bq=xQueueCreate(96,sizeof(Key));
  if(!wq||!bq){++st.errors;return;}
  if(mount()){if(!init(allBLE,false))++st.errors;st.lifetimeBLE=allBLE.count;unmount();}
  NimBLEDevice::init("");
  scanner=NimBLEDevice::getScan();
  scanner->setActiveScan(false);scanner->setInterval(100);scanner->setWindow(30);
  scanner->setAdvertisedDeviceCallbacks(&callback,true);scanner->setMaxResults(0);
  st.bleReady=true;
}
bool start(){
  if(!wq||!bq||!mount())return false;
  bool ok=init(wifi,true)&&init(ble,true);unmount();
  if(!ok){++st.errors;return false;}
  xQueueReset(wq);xQueueReset(bq);drops=0;st.wifi=st.ble=0;if(++runEpoch==0)++runEpoch;active=true;
  if(scanner){st.bleReady=scanner->start(0,scanEnded,false);if(!st.bleReady)++st.errors;}
  return true;
}
uint32_t epoch(){return active.load()?runEpoch:0;}
bool observeWiFi(const uint8_t* mac){
  if(!active.load()||!wq)return false;Key k{};memcpy(k.bytes,mac,6);
  if(xQueueSend(wq,&k,0)!=pdTRUE){++drops;return false;}return true;
}
void tick(){
  if(!active.load())return;
  uint32_t now=millis();if((uint32_t)(now-lastTick)<250)return;lastTick=now;
  if(!uxQueueMessagesWaiting(wq)&&!uxQueueMessagesWaiting(bq))return;
  if(!mount())return;
  drain(wq,wifi,false,24);drain(bq,ble,true,16);unmount();
  st.wifi=wifi.count;st.ble=ble.count;st.lifetimeBLE=allBLE.count;st.drops=drops.load();
}
void stop(){
  active=false;if(scanner&&scanner->isScanning())scanner->stop();
  if(wq&&bq&&(uxQueueMessagesWaiting(wq)||uxQueueMessagesWaiting(bq))){
    if(mount()){drain(wq,wifi,false,128);drain(bq,ble,true,96);unmount();}
    drops+=uxQueueMessagesWaiting(wq)+uxQueueMessagesWaiting(bq);
    xQueueReset(wq);xQueueReset(bq);
  }
  st.wifi=wifi.count;st.ble=ble.count;st.lifetimeBLE=allBLE.count;st.drops=drops.load();
  Serial.printf("[RUNINTEL] WIFI=%lu BLE=%lu drops=%lu errors=%lu\n",(unsigned long)st.wifi,(unsigned long)st.ble,(unsigned long)st.drops,(unsigned long)st.errors);
}
Status status(){return st;}
}
