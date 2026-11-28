#include "fg_dualcore.h"
#include <NimBLEDevice.h>
#include <esp_heap_caps.h>
#include <atomic>
namespace {
constexpr char service[]="7a3c1001-cc51-4c50-9a11-706169726564";
std::atomic<uint32_t> packets{0}, lastSeen{0};
std::atomic<int> linkRssi{0};
std::atomic<bool> enabled{false};
bool ready=false;
NimBLEScan* scanner=nullptr;
RTC_NOINIT_ATTR uint32_t initGuard;
class Receiver:public NimBLEAdvertisedDeviceCallbacks {
 void onResult(NimBLEAdvertisedDevice* d) override {
  if(!enabled.load() || !d->isAdvertisingService(NimBLEUUID(service)))return;
  linkRssi.store(d->getRSSI());lastSeen.store(millis());packets.fetch_add(1);
 }
} receiver;
void ended(NimBLEScanResults){}
}
namespace FGDualCore {
void start(){
 if(enabled.load())return;
 if(!ready){
  if(initGuard==0x44434f52){Serial.println("[DUAL] BLE init quarantined; power cycle required");return;}
  if(heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)<64*1024 ||
     heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)<24*1024){
    Serial.println("[DUAL] insufficient internal heap");return;
  }
  initGuard=0x44434f52;
  NimBLEDevice::init("");
  scanner=NimBLEDevice::getScan();
  if(!scanner){initGuard=0;return;}
  scanner->setAdvertisedDeviceCallbacks(&receiver,true);
  scanner->setActiveScan(false);
  scanner->setInterval(160);scanner->setWindow(32);
  scanner->setMaxResults(0);
  ready=true;initGuard=0;
 }
 packets.store(0);lastSeen.store(0);enabled.store(true);
}
void stop(){enabled.store(false);if(scanner&&scanner->isScanning())scanner->stop();}
void tick(){
 if(enabled.load()&&scanner&&!scanner->isScanning())scanner->start(3,ended,false);
}
Status status(){Status s;s.enabled=enabled.load();s.ready=ready;s.count=packets.load();s.lastSeen=lastSeen.load();s.rssi=linkRssi.load();return s;}
}
