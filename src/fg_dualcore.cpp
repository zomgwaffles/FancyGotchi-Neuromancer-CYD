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
namespace {
constexpr char service[]="7a3c1001-cc51-4c50-9a11-706169726564";
std::atomic<uint32_t> packets{0}, lastSeen{0};
std::atomic<int> linkRssi{0};
std::atomic<bool> enabled{false};
bool ready=false;
std::atomic<bool> ghostOn{false},c5On{true};
portMUX_TYPE ghostMux=portMUX_INITIALIZER_UNLOCKED;
FGDualCore::GhostStatus ghost;
portMUX_TYPE reportMux=portMUX_INITIALIZER_UNLOCKED;
DualReport latest;
uint32_t reports=0,reportAt=0;
ble_addr_t nodeAddress{};
std::atomic<bool> pullBusy{false},pullCancel{false};
portMUX_TYPE surveyMux=portMUX_INITIALIZER_UNLOCKED;
DualAP received[DUAL_MAX_AP], staging[DUAL_MAX_AP];
FGDualCore::SurveyStatus survey;
uint32_t receivedAt=0,receivedAge=0,nextPull=0;
struct PullTarget {ble_addr_t address;uint32_t epoch,seq;};
PullTarget target{};
struct HostTarget {ble_addr_t address{};uint64_t bridge=0;};
HostTarget hostTarget{},hostPeer{};
uint32_t hostSeen=0,hostAt=0,nextHostPull=0;
uint64_t linkedBridge=0;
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
 if(ok){hostAt=millis();linkedBridge=t.bridge;lastSeen.store(hostAt);packets.fetch_add(1);}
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
static void pullTask(void*){
 const PullTarget t=target;
 bool ok=false,truncated=false;
 uint16_t total=0,ap24=0,ap5=0;
 uint32_t age=0,duration=0,started=millis();
 NimBLEClient* client=NimBLEDevice::createClient();
 do {
  if(!client||pullCancel.load())break;
  client->setConnectTimeout(3000);
  if(!client->connect(NimBLEAddress(t.address),true,false,true))break;
  auto* service=client->getService(DUAL_SURVEY_SERVICE);if(!service)break;
  auto* request=service->getCharacteristic(DUAL_SURVEY_REQUEST);
  auto* reply=service->getCharacteristic(DUAL_SURVEY_REPLY);
  if(!request||!reply||!request->canWrite()||!reply->canRead())break;
  for(unsigned offset=0;offset<DUAL_MAX_AP;offset+=DUAL_PAGE_AP){
    if(pullCancel.load()||millis()-started>12000)break;
    DualRequest req;req.epoch=t.epoch;req.seq=t.seq;req.offset=offset;
    req.nonce=((uint64_t)esp_random()<<32)|esp_random();if(!req.nonce)req.nonce=1;
    if(!dualSurveySign(req)||!request->writeValue(reinterpret_cast<const uint8_t*>(&req),sizeof(req),true))break;
    const auto value=reply->readValue();
    if(value.size()!=sizeof(DualPage))break;
    DualPage page;memcpy(&page,value.data(),sizeof(page));
    if(page.magic!=0xa2||page.version!=1||page.epoch!=t.epoch||page.seq!=t.seq||page.nonce!=req.nonce||
       page.offset!=offset||page.total>DUAL_MAX_AP||offset>page.total||page.count>DUAL_PAGE_AP||
       page.count!=min((unsigned)DUAL_PAGE_AP,(unsigned)(page.total-offset))||
       page.ageMs>35000||page.durationMs>35000||page.truncated>1||!dualSurveyVerify(page))break;
    if(offset==0){total=page.total;truncated=page.truncated;duration=page.durationMs;}
    else if(total!=page.total||truncated!=(bool)page.truncated||duration!=page.durationMs)break;
    age=page.ageMs;
    bool valid=true;
    for(unsigned i=0;i<page.count&&valid;++i){
      const auto& a=page.ap[i];if(!dualAPValid(a)){valid=false;break;}
      for(unsigned j=0;j<offset+i;++j)if(!memcmp(staging[j].bssid,a.bssid,6)){valid=false;break;}
      if(valid){staging[offset+i]=a;if(a.channel<=14)++ap24;else ++ap5;}
    }
    if(!valid)break;
    if(offset+page.count==total){ok=true;break;}
  }
 }while(false);
 if(client){if(client->isConnected())client->disconnect();NimBLEDevice::deleteClient(client);}
 ok=ok&&!pullCancel.load()&&enabled.load();
 portENTER_CRITICAL(&surveyMux);
 ok=ok&&!pullCancel.load()&&enabled.load();
 if(ok){
   memcpy(received,staging,total*sizeof(DualAP));
   survey.epoch=t.epoch;survey.seq=t.seq;survey.count=total;survey.ap24=ap24;survey.ap5=ap5;
   survey.truncated=truncated;survey.durationMs=duration;++survey.completed;
   receivedAt=millis();receivedAge=age;
 }else if(!pullCancel.load())++survey.errors;
 portEXIT_CRITICAL(&surveyMux);
 if(ok)Serial.printf("[C5 AP] survey=%lu records=%u 2G=%u 5G=%u truncated=%u duration=%lu ms\n",(unsigned long)t.seq,total,ap24,ap5,truncated,(unsigned long)duration);
 else if(!pullCancel.load())Serial.println("[C5 AP] transfer failed; retry on next eligible survey");
 pullBusy.store(false);
 vTaskDelete(nullptr);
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
  if(!c5On.load())return;
  if(d->haveManufacturerData()){
    const auto data=d->getManufacturerData();
    if(data.size()==sizeof(GridHostAdvert)){
      GridHostAdvert a;memcpy(&a,data.data(),sizeof(a));
      if(gridHostAdvertValid(a,FG_DUAL_KEY_READY)){
        const uint32_t now=millis();
        portENTER_CRITICAL(&reportMux);
        if(!hostSeen||hostPeer.bridge==a.id||now-hostSeen>35000){
          hostPeer.address=*d->getAddress().getBase();hostPeer.bridge=a.id;hostSeen=now;
          linkRssi.store(d->getRSSI());
        }
        portEXIT_CRITICAL(&reportMux);
        return;
      }
    }
    if(data.size()==sizeof(DualReport)){
      DualReport r;memcpy(&r,data.data(),sizeof(r));
      if(dualVerify(r)){
        portENTER_CRITICAL(&reportMux);
        const bool newer=!reports||r.epoch>latest.epoch||(r.epoch==latest.epoch&&r.seq>latest.seq);
        if(newer){latest=r;nodeAddress=*d->getAddress().getBase();++reports;reportAt=millis();}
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
enum class ReceiverIssue:uint8_t { None, LowHeap, Quarantine, InitFailed, NoScanner, ScanFailed };
ReceiverIssue receiverIssue=ReceiverIssue::None;
bool maintainSeen=false;
}
namespace FGDualCore {
void setGhostEnabled(bool on){
 const bool previous=ghostOn.exchange(on);
 if(on&&!previous)resetGhost();
}
void resetGhost(){portENTER_CRITICAL(&ghostMux);ghost={};portEXIT_CRITICAL(&ghostMux);}
GhostStatus ghostStatus(){
 portENTER_CRITICAL(&ghostMux);GhostStatus s=ghost;portEXIT_CRITICAL(&ghostMux);
 s.listening=ghostOn.load()&&enabled.load()&&!pullBusy.load()&&scanner&&scanner->isScanning();return s;
}
void begin(){
 Preferences p;
 if(p.begin("fg-dual",true)){autoOn=p.getBool("auto",true);p.end();}
 c5On.store(autoOn);
 Serial.printf("[DUAL] auto monitor=%s\n",autoOn?"ON":"OFF");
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
 if(!enabled.load()&&(int32_t)(now-nextAttempt)>=0){
   nextAttempt=now+15000;start();
 }
 tick();
}
void start(){
 if(enabled.load())return;
 if(!ready){
  if(esp_reset_reason()==ESP_RST_POWERON && !attempted)initGuard=0;
  if(initGuard==0x44434f52){receiverIssue=ReceiverIssue::Quarantine;Serial.println("[DUAL] BLE init quarantined; power cycle required");return;}
  if(heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)<64*1024 ||
     heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)<24*1024){
    receiverIssue=ReceiverIssue::LowHeap;Serial.printf("[DUAL] insufficient internal heap free=%u largest=%u\n",(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT));return;
  }
  initGuard=0x44434f52;
  attempted=true;
  Serial.printf("[DUAL] controller=%d internal=%u largest=%u IDF=%s\n",(int)esp_bt_controller_get_status(),(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),esp_get_idf_version());Serial.flush();
  if(!NimBLEDevice::init("")){receiverIssue=ReceiverIssue::InitFailed;Serial.println("[DUAL] NimBLE init failed; restart required");return;}
  NimBLEDevice::setMTU(247);
  scanner=NimBLEDevice::getScan();
  if(!scanner){receiverIssue=ReceiverIssue::NoScanner;initGuard=0;Serial.println("[DUAL] BLE scanner unavailable");return;}
  scanner->setScanCallbacks(&receiver,true);
  scanner->setActiveScan(false);
  scanner->setInterval(160);scanner->setWindow(64);
  scanner->setDuplicateFilter(false);
  scanner->setMaxResults(0);
  ready=true;initGuard=0;
  Serial.printf("[DUAL] after BLE init free=%u largest=%u\n",(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT));
 }
 if(pullBusy.load())return;
 packets.store(0);lastSeen.store(0);nextScan=0;nextPull=0;nextHostPull=0;
 portENTER_CRITICAL(&surveyMux);receivedAt=0;survey.epoch=survey.seq=0;survey.count=survey.ap24=survey.ap5=0;portEXIT_CRITICAL(&surveyMux);
 portENTER_CRITICAL(&reportMux);reportAt=0;hostSeen=hostAt=0;hostPeer=HostTarget{};linkedBridge=0;portEXIT_CRITICAL(&reportMux);
 receiverIssue=ReceiverIssue::None;
 enabled.store(true);
 Serial.println("[DUAL] heartbeat monitor enabled");
}
void stop(){
 enabled.store(false);pullCancel.store(true);
 if(scanner&&!pullBusy.load()&&scanner->isScanning())scanner->stop();
 portENTER_CRITICAL(&surveyMux);receivedAt=0;survey.count=survey.ap24=survey.ap5=0;portEXIT_CRITICAL(&surveyMux);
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
 PullTarget t{};bool eligible=false;
 portENTER_CRITICAL(&reportMux);
 if(!hostEligible&&autoOn&&FG_DUAL_KEY_READY&&reportAt&&now-reportAt<20000&&(latest.flags&1)){
   t={nodeAddress,latest.epoch,latest.seq};eligible=true;
 }
 portEXIT_CRITICAL(&reportMux);
 const auto previous=surveyStatus();
 if(eligible&&(t.epoch!=previous.epoch||t.seq!=previous.seq)&&(int32_t)(now-nextPull)>=0){
   nextPull=now+5000;
   if(heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)>=24*1024 &&
      heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)>=10*1024){
     if(scanner->isScanning())scanner->stop();
     if(!scanner->isScanning()){
       target=t;pullCancel.store(false);pullBusy.store(true);
       if(xTaskCreate(pullTask,"c5-pull",6144,nullptr,1,nullptr)==pdPASS)return;
       pullBusy.store(false);Serial.println("[C5 AP] worker allocation failed");
     }
   }else Serial.println("[C5 AP] low heap; survey pull deferred");
 }
 if(!scanner->isScanning()&&(int32_t)(now-nextScan)>=0){nextScan=now+1000;if(!scanner->start(0,false,true)){receiverIssue=ReceiverIssue::ScanFailed;Serial.println("[DUAL] scan start failed");}else receiverIssue=ReceiverIssue::None;}
 else if(scanner->isScanning()&&receiverIssue==ReceiverIssue::ScanFailed)receiverIssue=ReceiverIssue::None;
}
SurveyStatus surveyStatus(){
 portENTER_CRITICAL(&surveyMux);
 SurveyStatus s=survey;const uint32_t now=millis();
 s.ageMs=receivedAt?receivedAge+(uint32_t)(now-receivedAt):0;
 s.fresh=autoOn&&enabled.load()&&receivedAt&&s.ageMs<=35000;
 if(!s.fresh)s.count=s.ap24=s.ap5=0;
 portEXIT_CRITICAL(&surveyMux);
 s.busy=pullBusy.load();return s;
}
size_t copySurvey(DualAP* out,size_t capacity){
 if(!out||!capacity)return 0;
 portENTER_CRITICAL(&surveyMux);
 const bool fresh=autoOn&&enabled.load()&&receivedAt&&receivedAge+(uint32_t)(millis()-receivedAt)<=35000;
 const size_t n=fresh?min(capacity,(size_t)survey.count):0;
 if(n)memcpy(out,received,n*sizeof(DualAP));
 portEXIT_CRITICAL(&surveyMux);return n;
}
bool surveyRecord(uint32_t epoch,uint32_t seq,uint16_t index,DualAP& out){
 portENTER_CRITICAL(&surveyMux);
 const bool ok=autoOn&&enabled.load()&&receivedAt&&receivedAge+(uint32_t)(millis()-receivedAt)<=35000&&survey.epoch==epoch&&survey.seq==seq&&index<survey.count;
 if(ok)out=received[index];
 portEXIT_CRITICAL(&surveyMux);
 return ok;
}
Status status(){Status s;s.enabled=enabled.load()&&autoOn;s.ready=ready;s.count=packets.load();s.lastSeen=lastSeen.load();s.rssi=linkRssi.load();s.keyReady=FG_DUAL_KEY_READY;portENTER_CRITICAL(&reportMux);s.reports=reports;s.reportAt=reportAt;s.verified=s.enabled&&reports&&reportAt&&(uint32_t)(millis()-reportAt)<35000;s.scanOk=s.verified&&(latest.flags&1);s.dualBand=s.verified&&(latest.flags&2);if(s.scanOk){s.ap24=latest.ap24;s.ap5=latest.ap5;}
 const bool hostLinked=s.enabled&&hostAt&&(uint32_t)(millis()-hostAt)<35000;
 if(hostLinked){s.verified=true;s.scanOk=false;s.dualBand=false;s.ap24=s.ap5=0;s.reportAt=hostAt;}
 portEXIT_CRITICAL(&reportMux);
 const uint32_t now=millis();
 if(!autoOn){s.link=LinkState::Off;s.reason="OFF";}
 else if(maintainSeen&&!lastAllowed){s.link=LinkState::Paused;s.reason="RADIO PAUSED";}
 else if(!s.keyReady){s.link=LinkState::Fault;s.reason="NO KEY";}
 else if(receiverIssue==ReceiverIssue::Quarantine||receiverIssue==ReceiverIssue::InitFailed){
   s.link=LinkState::Fault;s.reason=receiverIssue==ReceiverIssue::Quarantine?"POWER CYCLE":"BLE INIT FAILED";
 }else if(s.verified){s.link=LinkState::Linked;s.reason=hostLinked?"ARRAY LINKED":s.scanOk?"LINKED":"C5 SCAN WAIT";}
 else if(receiverIssue==ReceiverIssue::LowHeap||receiverIssue==ReceiverIssue::NoScanner){
   s.link=LinkState::Retrying;s.reason=receiverIssue==ReceiverIssue::LowHeap?"LOW HEAP":"NO SCANNER";
   if((int32_t)(nextAttempt-now)>0)s.retryMs=nextAttempt-now;
 }else if(receiverIssue==ReceiverIssue::ScanFailed){
   s.link=LinkState::Retrying;s.reason="BLE SCAN RETRY";
   if((int32_t)(nextScan-now)>0)s.retryMs=nextScan-now;
 }else if(s.enabled&&s.reportAt){
   s.link=LinkState::Retrying;s.reason="SIGNAL LOST";
 }else{
   s.link=LinkState::Connecting;s.reason=s.enabled?"SEARCHING":"STARTING";
 }
 return s;
}
}
