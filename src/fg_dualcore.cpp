#include "fg_dualcore.h"
#include "fg_dual_protocol.h"
#include <cstring>
#include <Preferences.h>
#include <NimBLEDevice.h>
#include <esp_heap_caps.h>
#include <atomic>
#include <esp_bt.h>
#include <esp_system.h>
namespace {
constexpr char service[]="7a3c1001-cc51-4c50-9a11-706169726564";
std::atomic<uint32_t> packets{0}, lastSeen{0};
std::atomic<int> linkRssi{0};
std::atomic<bool> enabled{false};
bool ready=false;
portMUX_TYPE reportMux=portMUX_INITIALIZER_UNLOCKED;
DualReport latest;
uint32_t reports=0,reportAt=0;
NimBLEScan* scanner=nullptr;
RTC_NOINIT_ATTR uint32_t initGuard;
class Receiver:public NimBLEScanCallbacks {
 void onResult(const NimBLEAdvertisedDevice* d) override {
  if(!enabled.load())return;
  if(d->haveManufacturerData()){
    const auto data=d->getManufacturerData();
    if(data.size()==sizeof(DualReport)){
      DualReport r;memcpy(&r,data.data(),sizeof(r));
      if(dualVerify(r)){
        portENTER_CRITICAL(&reportMux);
        const bool newer=!reports||r.epoch>latest.epoch||(r.epoch==latest.epoch&&r.seq>latest.seq);
        if(newer){latest=r;++reports;reportAt=millis();}
        portEXIT_CRITICAL(&reportMux);
        if(newer){linkRssi.store(d->getRSSI());lastSeen.store(millis());packets.fetch_add(1);}
        return;
      }
    }
  }
  if(!FG_DUAL_KEY_READY && d->isAdvertisingService(NimBLEUUID(service))){
    linkRssi.store(d->getRSSI());lastSeen.store(millis());packets.fetch_add(1);
  }
 }
} receiver;
uint32_t nextScan=0;
bool attempted=false;
bool autoOn=true, lastAllowed=false;
uint32_t nextAttempt=0;
}
namespace FGDualCore {
void begin(){
 Preferences p;
 if(p.begin("fg-dual",true)){autoOn=p.getBool("auto",true);p.end();}
 Serial.printf("[DUAL] auto monitor=%s\n",autoOn?"ON":"OFF");
}
bool autoEnabled(){return autoOn;}
bool setAutoEnabled(bool on){
 if(on==autoOn)return true;
 Preferences p;if(!p.begin("fg-dual",false)){Serial.println("[DUAL] setting save failed");return false;}
 const bool saved=p.putBool("auto",on)==1;p.end();
 if(!saved){Serial.println("[DUAL] setting save failed");return false;}
 autoOn=on;nextAttempt=0;
 if(!on)stop();
 Serial.printf("[DUAL] auto monitor=%s\n",autoOn?"ON":"OFF");return true;
}
void maintain(bool allowed){
 if(!allowed||!autoOn){if(enabled.load())stop();lastAllowed=false;return;}
 const uint32_t now=millis();
 if(!lastAllowed){nextAttempt=now;lastAllowed=true;}
 if(!enabled.load()&&(int32_t)(now-nextAttempt)>=0){
   nextAttempt=now+15000;start();
 }
 tick();
}
void start(){
 if(enabled.load())return;
 if(!ready){
  if(esp_reset_reason()==ESP_RST_POWERON && !attempted)initGuard=0;
  if(initGuard==0x44434f52){Serial.println("[DUAL] BLE init quarantined; power cycle required");return;}
  if(heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)<64*1024 ||
     heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)<24*1024){
    Serial.println("[DUAL] insufficient internal heap");return;
  }
  initGuard=0x44434f52;
  attempted=true;
  Serial.printf("[DUAL] controller=%d internal=%u largest=%u IDF=%s\n",(int)esp_bt_controller_get_status(),(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),esp_get_idf_version());Serial.flush();
  if(!NimBLEDevice::init("")){Serial.println("[DUAL] NimBLE init failed; restart required");return;}
  scanner=NimBLEDevice::getScan();
  if(!scanner){initGuard=0;return;}
  scanner->setScanCallbacks(&receiver,true);
  scanner->setActiveScan(false);
  scanner->setInterval(160);scanner->setWindow(64);
  scanner->setDuplicateFilter(false);
  scanner->setMaxResults(0);
  ready=true;initGuard=0;
 }
 packets.store(0);lastSeen.store(0);nextScan=0;
 portENTER_CRITICAL(&reportMux);reportAt=0;portEXIT_CRITICAL(&reportMux);
 enabled.store(true);
 Serial.println("[DUAL] heartbeat monitor enabled");
}
void stop(){enabled.store(false);if(scanner&&scanner->isScanning())scanner->stop();Serial.println("[DUAL] heartbeat monitor stopped");}
void tick(){
 if(enabled.load()&&scanner&&!scanner->isScanning()&&(int32_t)(millis()-nextScan)>=0){nextScan=millis()+1000;if(!scanner->start(0,false,true))Serial.println("[DUAL] scan start failed");}
}
Status status(){Status s;s.enabled=enabled.load();s.ready=ready;s.count=packets.load();s.lastSeen=lastSeen.load();s.rssi=linkRssi.load();s.keyReady=FG_DUAL_KEY_READY;portENTER_CRITICAL(&reportMux);s.reports=reports;s.reportAt=reportAt;s.verified=s.enabled&&reports&&reportAt&&(uint32_t)(millis()-reportAt)<35000;s.scanOk=s.verified&&(latest.flags&1);s.dualBand=s.verified&&(latest.flags&2);if(s.scanOk){s.ap24=latest.ap24;s.ap5=latest.ap5;}portEXIT_CRITICAL(&reportMux);return s;}
}
