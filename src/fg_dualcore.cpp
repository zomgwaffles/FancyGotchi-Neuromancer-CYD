#include "fg_dualcore.h"
#include "fg_dual_protocol.h"
#include "grid_host_status.h"
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <cstring>
#include <Preferences.h>
#include <NimBLEDevice.h>
#include <esp_heap_caps.h>
#include <atomic>
#include <esp_bt.h>
#include <esp_system.h>
#include <esp_random.h>
// P4A.2: bridge-only receiver. Legacy single-C5 survey transport and buffers retired.
namespace {
std::atomic<uint32_t> packets{0},lastSeen{0};
std::atomic<int> linkRssi{0};
std::atomic<bool> enabled{false},ghostOn{false},c5On{true};
bool ready=false;
portMUX_TYPE ghostMux=portMUX_INITIALIZER_UNLOCKED;
FGDualCore::GhostStatus ghost;
portMUX_TYPE reportMux=portMUX_INITIALIZER_UNLOCKED;
std::atomic<bool> pullBusy{false},pullCancel{false};
struct HostTarget {ble_addr_t address{};uint64_t bridge=0;};
HostTarget hostTarget{},hostPeer{};
uint32_t hostSeen=0,hostAt=0,nextHostPull=0;
static void hostTask(void*){
 const HostTarget t=hostTarget;
 bool ok=false;GridHostReply r;
 NimBLEClient* client=NimBLEDevice::createClient();
 do{
  if(!client||pullCancel.load())break;
  client->setConnectTimeout(3000);
  if(!client->connect(NimBLEAddress(t.address),true,false,true))break;
  auto* svc=client->getService(GRID_HOST_SERVICE);if(!svc)break;
  auto* cc=svc->getCharacteristic(GRID_HOST_CHALLENGE);
  auto* rq=svc->getCharacteristic(GRID_HOST_REQUEST);
  auto* rp=svc->getCharacteristic(GRID_HOST_REPLY);
  if(!cc||!rq||!rp||!cc->canRead()||!rq->canWrite()||!rp->canRead()||pullCancel.load())break;
  GridHostChallenge c;const auto cv=cc->readValue();if(cv.size()!=sizeof(c))break;
  memcpy(&c,cv.data(),sizeof(c));if(!c.session||!c.challenge)break;
  GridHostRequest q;q.bridge=t.bridge;q.controller=ESP.getEfuseMac();q.session=c.session;q.challenge=c.challenge;
  q.nonce=((uint64_t)esp_random()<<32)|esp_random();if(!q.nonce)q.nonce=1;
  if(!gridHostSign(q,FG_DUAL_KEY_READY)||!rq->writeValue(reinterpret_cast<const uint8_t*>(&q),sizeof(q),true))break;
  const auto rv=rp->readValue();if(rv.size()!=sizeof(r))break;memcpy(&r,rv.data(),sizeof(r));
  ok=gridHostReplyValid(r,q,FG_DUAL_KEY_READY);
 }while(false);
 if(client){if(client->isConnected())client->disconnect();NimBLEDevice::deleteClient(client);}
 portENTER_CRITICAL(&reportMux);
 ok=ok&&!pullCancel.load()&&enabled.load();
 if(ok){hostAt=millis();lastSeen.store(hostAt);packets.fetch_add(1);}
 portEXIT_CRITICAL(&reportMux);
 if(ok){
  Serial.printf("[ARRAY HOST] VERIFIED bridge=%016llX guard=%u\n",(unsigned long long)t.bridge,r.guard);
  const char* names[]={"WIFI_2G","WIFI_5G","BLE_SCAN"};
  for(unsigned i=0;i<3;++i){const auto& s=r.slots[i];
   Serial.printf("[ARRAY HOST] role=%s owner=%016llX complete=%u records=%u age_ms=%lu truncated=%u\n",names[i],(unsigned long long)s.owner,s.complete,s.records,(unsigned long)s.ageMs,s.truncated);
  }
 }else if(!pullCancel.load())Serial.println("[ARRAY HOST] poll failed; retry scheduled");
 pullBusy.store(false);vTaskDelete(nullptr);
}
NimBLEScan* scanner=nullptr;
RTC_NOINIT_ATTR uint32_t initGuard;
class Receiver:public NimBLEScanCallbacks {
 void onResult(const NimBLEAdvertisedDevice* d) override {
  if(!enabled.load())return;
  if(ghostOn.load()){
    const int rssi=d->getRSSI();
    const bool manufacturer=d->haveManufacturerData();
    portENTER_CRITICAL(&ghostMux);
    if(ghostOn.load()){
      ++ghost.advertisements;if(manufacturer)++ghost.manufacturer;
      if(rssi>=-60)++ghost.strong;else if(rssi>=-80)++ghost.medium;else ++ghost.weak;
    }
    portEXIT_CRITICAL(&ghostMux);
  }
  if(!c5On.load()||!d->haveManufacturerData())return;
  const auto data=d->getManufacturerData();
  if(data.size()!=sizeof(GridHostAdvert))return;
  GridHostAdvert a;memcpy(&a,data.data(),sizeof(a));
  if(!gridHostAdvertValid(a,FG_DUAL_KEY_READY))return;
  const uint32_t now=millis();
  portENTER_CRITICAL(&reportMux);
  if(!hostSeen||hostPeer.bridge==a.id||now-hostSeen>35000){
    hostPeer.address=*d->getAddress().getBase();hostPeer.bridge=a.id;hostSeen=now;
    linkRssi.store(d->getRSSI());
  }
  portEXIT_CRITICAL(&reportMux);
 }
} receiver;
uint32_t nextScan=0;
bool attempted=false;
bool autoOn=true,lastAllowed=false;
uint32_t nextAttempt=0;
enum class ReceiverIssue:uint8_t { None, LowHeap, Quarantine, InitFailed, NoScanner, ScanFailed };
ReceiverIssue receiverIssue=ReceiverIssue::None;
bool maintainSeen=false;
}
namespace FGDualCore {
void setGhostEnabled(bool on){const bool previous=ghostOn.exchange(on);if(on&&!previous)resetGhost();}
void resetGhost(){portENTER_CRITICAL(&ghostMux);ghost={};portEXIT_CRITICAL(&ghostMux);}
GhostStatus ghostStatus(){
 portENTER_CRITICAL(&ghostMux);GhostStatus s=ghost;portEXIT_CRITICAL(&ghostMux);
 s.listening=ghostOn.load()&&enabled.load()&&!pullBusy.load()&&scanner&&scanner->isScanning();return s;
}
void begin(){
 Preferences p;
 if(p.begin("fg-dual",true)){autoOn=p.getBool("auto",true);p.end();}
 c5On.store(autoOn);
 Serial.printf("[DUAL] auto monitor=%s / BRIDGE ONLY P4A.2\n",autoOn?"ON":"OFF");
}
bool autoEnabled(){return autoOn;}
bool setAutoEnabled(bool on){
 if(on==autoOn)return true;
 Preferences p;if(!p.begin("fg-dual",false)){Serial.println("[DUAL] setting save failed");return false;}
 const bool saved=p.putBool("auto",on)==1;p.end();
 if(!saved){Serial.println("[DUAL] setting save failed");return false;}
 autoOn=on;c5On.store(on);nextAttempt=0;
 if(!on)stop();
 Serial.printf("[DUAL] auto monitor=%s\n",autoOn?"ON":"OFF");return true;
}
void maintain(bool allowed){
 maintainSeen=true;
 if(!allowed||(!autoOn&&!ghostOn.load())){if(enabled.load())stop();lastAllowed=false;return;}
 const uint32_t now=millis();
 if(!lastAllowed){nextAttempt=now;lastAllowed=true;}
 if(!enabled.load()&&(int32_t)(now-nextAttempt)>=0){nextAttempt=now+15000;start();}
 tick();
}
void start(){
 if(enabled.load())return;
 if(!ready){
  if(esp_reset_reason()==ESP_RST_POWERON&&!attempted)initGuard=0;
  if(initGuard==0x44434f52){receiverIssue=ReceiverIssue::Quarantine;Serial.println("[DUAL] BLE init quarantined; power cycle required");return;}
  if(heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)<64*1024 ||
     heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)<24*1024){
    receiverIssue=ReceiverIssue::LowHeap;Serial.printf("[DUAL] insufficient internal heap free=%u largest=%u\n",(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT));return;
  }
  initGuard=0x44434f52;attempted=true;
  Serial.printf("[DUAL] controller=%d internal=%u largest=%u IDF=%s\n",(int)esp_bt_controller_get_status(),(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),esp_get_idf_version());Serial.flush();
  if(!NimBLEDevice::init("")){receiverIssue=ReceiverIssue::InitFailed;Serial.println("[DUAL] NimBLE init failed; restart required");return;}
  NimBLEDevice::setMTU(247);scanner=NimBLEDevice::getScan();
  if(!scanner){receiverIssue=ReceiverIssue::NoScanner;initGuard=0;Serial.println("[DUAL] BLE scanner unavailable");return;}
  scanner->setScanCallbacks(&receiver,true);scanner->setActiveScan(false);
  scanner->setInterval(160);scanner->setWindow(64);scanner->setDuplicateFilter(false);scanner->setMaxResults(0);
  ready=true;initGuard=0;
  Serial.printf("[DUAL] after BLE init free=%u largest=%u\n",(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT));
 }
 if(pullBusy.load())return;
 packets.store(0);lastSeen.store(0);nextScan=0;nextHostPull=0;
 portENTER_CRITICAL(&reportMux);hostSeen=hostAt=0;hostPeer=HostTarget{};portEXIT_CRITICAL(&reportMux);
 receiverIssue=ReceiverIssue::None;enabled.store(true);
 Serial.println("[DUAL] heartbeat monitor enabled");
}
void stop(){
 enabled.store(false);pullCancel.store(true);
 if(scanner&&!pullBusy.load()&&scanner->isScanning())scanner->stop();
 portENTER_CRITICAL(&reportMux);hostAt=0;portEXIT_CRITICAL(&reportMux);
 Serial.println("[DUAL] heartbeat monitor stopped");
}
void tick(){
 if(!enabled.load()||!scanner||pullBusy.load())return;
 const uint32_t now=millis();
 HostTarget ht{};bool hostEligible=false;
 portENTER_CRITICAL(&reportMux);
 if(autoOn&&FG_DUAL_KEY_READY&&hostSeen&&(uint32_t)(now-hostSeen)<20000){ht=hostPeer;hostEligible=true;}
 portEXIT_CRITICAL(&reportMux);
 if(hostEligible&&(int32_t)(now-nextHostPull)>=0){
   nextHostPull=now+15000+esp_random()%2000;
   if(heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)>=24*1024&&heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)>=10*1024){
     if(scanner->isScanning())scanner->stop();
     if(!scanner->isScanning()){
       hostTarget=ht;pullCancel.store(false);pullBusy.store(true);
       if(xTaskCreate(hostTask,"array-host",6144,nullptr,1,nullptr)==pdPASS)return;
       pullBusy.store(false);Serial.println("[ARRAY HOST] worker allocation failed");
     }
   }else Serial.println("[ARRAY HOST] low heap; poll deferred");
 }
 if(!scanner->isScanning()&&(int32_t)(now-nextScan)>=0){nextScan=now+1000;if(!scanner->start(0,false,true)){receiverIssue=ReceiverIssue::ScanFailed;Serial.println("[DUAL] scan start failed");}else receiverIssue=ReceiverIssue::None;}
 else if(scanner->isScanning()&&receiverIssue==ReceiverIssue::ScanFailed)receiverIssue=ReceiverIssue::None;
}
// Compatibility API for existing UI/logging callers. No remote record import until P4C.
// Never advertise summary counts as actual records or write synthetic observations.
SurveyStatus surveyStatus(){SurveyStatus s;s.busy=pullBusy.load();return s;}
size_t copySurvey(DualAP*,size_t){return 0;}
bool surveyRecord(uint32_t,uint32_t,uint16_t,DualAP&){return false;}
Status status(){
 Status s;s.enabled=enabled.load()&&autoOn;s.ready=ready;s.rssi=linkRssi.load();s.keyReady=FG_DUAL_KEY_READY;
 const uint32_t now=millis();
 portENTER_CRITICAL(&reportMux);
 s.count=packets.load();s.reports=s.count;s.lastSeen=lastSeen.load();s.reportAt=hostAt;
 s.verified=s.enabled&&hostAt&&(uint32_t)(now-hostAt)<35000;
 portEXIT_CRITICAL(&reportMux);
 if(!autoOn){s.link=LinkState::Off;s.reason="OFF";}
 else if(maintainSeen&&!lastAllowed){s.link=LinkState::Paused;s.reason="RADIO PAUSED";}
 else if(!s.keyReady){s.link=LinkState::Fault;s.reason="NO KEY";}
 else if(receiverIssue==ReceiverIssue::Quarantine||receiverIssue==ReceiverIssue::InitFailed){s.link=LinkState::Fault;s.reason=receiverIssue==ReceiverIssue::Quarantine?"POWER CYCLE":"BLE INIT FAILED";}
 else if(s.verified){s.link=LinkState::Linked;s.reason="ARRAY LINKED";}
 else if(receiverIssue==ReceiverIssue::LowHeap||receiverIssue==ReceiverIssue::NoScanner){s.link=LinkState::Retrying;s.reason=receiverIssue==ReceiverIssue::LowHeap?"LOW HEAP":"NO SCANNER";if((int32_t)(nextAttempt-now)>0)s.retryMs=nextAttempt-now;}
 else if(receiverIssue==ReceiverIssue::ScanFailed){s.link=LinkState::Retrying;s.reason="BLE SCAN RETRY";if((int32_t)(nextScan-now)>0)s.retryMs=nextScan-now;}
 else if(s.enabled&&s.reportAt){s.link=LinkState::Retrying;s.reason="SIGNAL LOST";}
 else{s.link=LinkState::Connecting;s.reason=s.enabled?"SEARCHING":"STARTING";}
 return s;
}
}
