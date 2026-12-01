// C5 passive Wi-Fi survey and authenticated, bounded GATT record transfer.
#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <Preferences.h>
#include <NimBLEDevice.h>
#include "array_gatt.h"

// Collector configuration: 0=AUTO, 2=2.4GHz, 5=5GHz
#define GRID_COLLECTOR_BAND 2

#if GRID_COLLECTOR_BAND == 2
static constexpr auto collectorBand=WIFI_BAND_MODE_2G_ONLY;
static constexpr const char* bandName="2G";
#elif GRID_COLLECTOR_BAND == 5
static constexpr auto collectorBand=WIFI_BAND_MODE_5G_ONLY;
static constexpr const char* bandName="5G";
#elif GRID_COLLECTOR_BAND == 0
static constexpr auto collectorBand=WIFI_BAND_MODE_AUTO;
static constexpr const char* bandName="AUTO";
#else
#error Invalid collector band
#endif
static NimBLEAdvertising* adv=nullptr;
static NimBLEServer* server=nullptr;
static NimBLECharacteristic* reply=nullptr;
static ArrayMsg report;
static uint32_t epoch=0;static uint64_t nodeId=0;
static uint32_t nextScan=0, scanStart=0;
static bool scanning=false, bandOk=false, running=false;
static portMUX_TYPE surveyMux=portMUX_INITIALIZER_UNLOCKED;
static DualAP snapshot[DUAL_MAX_AP], work[DUAL_MAX_AP];
static uint16_t snapshotCount=0;
static uint32_t snapshotSeq=0,snapshotEnd=0,snapshotDuration=0;
static bool snapshotTruncated=false;
class RequestHandler:public NimBLECharacteristicCallbacks {
 void onWrite(NimBLECharacteristic* c,NimBLEConnInfo&) override {
  const auto value=c->getValue();
  DualRequest req;
  DualPage page;
  const uint8_t invalid=0;
  reply->setValue(&invalid,1);
  if(value.size()!=sizeof(req)){Serial.println("[COLLECTOR] REJECT request size");return;}
  memcpy(&req,value.data(),sizeof(req));
  if(req.magic!=0xa1||req.version!=1||(req.epoch!=0&&req.epoch!=epoch)||!req.nonce||
      req.node!=nodeId||req.offset%DUAL_PAGE_AP||!dualSurveyVerify(req)){Serial.println("[COLLECTOR] REJECT request validation");return;}
  portENTER_CRITICAL(&surveyMux);
  const bool match=snapshotSeq && req.seq==snapshotSeq && req.offset<=snapshotCount;
  if(match){
    page.epoch=epoch;page.seq=snapshotSeq;page.nonce=req.nonce;
    page.ageMs=millis()-snapshotEnd;page.durationMs=snapshotDuration;
    page.total=snapshotCount;page.offset=req.offset;page.truncated=snapshotTruncated;
    page.count=min((unsigned)DUAL_PAGE_AP,(unsigned)(snapshotCount-req.offset));
    for(unsigned i=0;i<page.count;++i)page.ap[i]=snapshot[req.offset+i];
  }
  portEXIT_CRITICAL(&surveyMux);
  if(!match)Serial.printf("[COLLECTOR] REJECT snapshot mismatch requested=%u\n",(unsigned)req.seq); else if(dualSurveySign(page))reply->setValue(reinterpret_cast<const uint8_t*>(&page),sizeof(page));
 }
} requestHandler;
class ServerHandler:public NimBLEServerCallbacks {
 void onDisconnect(NimBLEServer*,NimBLEConnInfo&,int) override {
  const uint8_t invalid=0;if(reply)reply->setValue(&invalid,1);
 }
} serverHandler;
static void publish(uint16_t count,bool truncated,uint32_t duration){
  if(++report.seq==0)++report.seq;report.count=count;report.slot=1;
  portENTER_CRITICAL(&surveyMux);
  snapshotSeq=report.seq;
  snapshotCount=count;snapshotEnd=millis();snapshotDuration=duration;
  snapshotTruncated=truncated;
  memcpy(snapshot,work,count*sizeof(DualAP));
  portEXIT_CRITICAL(&surveyMux);
  if(!mac(report,false))return;
  NimBLEAdvertisementData data;
  if(!data.setFlags(0x06)||!data.setManufacturerData(reinterpret_cast<const uint8_t*>(&report),sizeof(report)))return;
  adv->stop();
  if(!adv->setAdvertisementData(data)||(!server->getConnectedCount()&&!adv->start())){
    Serial.println("[C5] advertise failed");return;
  }
  Serial.printf("[COLLECTOR] survey=%u records=%u truncated=%u duration=%lu ms\n",report.seq,count,truncated,(unsigned long)duration);
}
void setup(){
  Serial.begin(115200);nodeId=ESP.getEfuseMac();report.id=nodeId;report.kind=11;
  if(!ARRAY_KEY_READY){Serial.println("[C5] Missing local pairing key; no transmission");return;}
  Preferences prefs;
  if(!prefs.begin("dualcore",false)){Serial.println("[C5] epoch storage failed");return;}
  epoch=prefs.getUInt("epoch",0)+1;
  if(!epoch||prefs.putUInt("epoch",epoch)!=sizeof(uint32_t)){prefs.end();Serial.println("[C5] epoch write failed");return;}
  prefs.end();report.seq=(uint16_t)(epoch*257u);
  WiFi.persistent(false);WiFi.mode(WIFI_STA);WiFi.setAutoReconnect(false);
  WiFi.disconnect(false,false);
  bandOk=esp_wifi_set_band_mode(collectorBand)==ESP_OK;
  if(!bandOk){Serial.println("[COLLECTOR] BAND CONFIG FAILED");return;}
  if(!NimBLEDevice::init("GRID-GATT")){Serial.println("[C5] BLE init failed");return;}
  NimBLEDevice::setMTU(247);
  server=NimBLEDevice::createServer();
  if(!server)return;
  server->setCallbacks(&serverHandler,false);
  auto* service=server->createService(DUAL_SURVEY_SERVICE);
  if(!service)return;
  auto* request=service->createCharacteristic(DUAL_SURVEY_REQUEST,NIMBLE_PROPERTY::WRITE,sizeof(DualRequest));
  reply=service->createCharacteristic(DUAL_SURVEY_REPLY,NIMBLE_PROPERTY::READ,sizeof(DualPage));
  if(!request||!reply)return;
  request->setCallbacks(&requestHandler);
  const uint8_t invalid=0;reply->setValue(&invalid,1);
  service->start();server->start();server->advertiseOnDisconnect(true);
  adv=NimBLEDevice::getAdvertising();if(!adv)return;
  adv->setConnectableMode(BLE_GAP_CONN_MODE_UND);
  adv->setMinInterval(320);adv->setMaxInterval(480);
  running=true;Serial.printf("[COLLECTOR] GATT BENCH / BAND=%s / DWELL=150 / BLE PAUSE / NODE=%012llX\n",bandName,(unsigned long long)nodeId);
}
void loop(){
  if(!running){delay(1000);return;}
  const uint32_t now=millis();
  // Retain the last survey while a client is retrieving pages.
  if(!scanning && !server->getConnectedCount() && (int32_t)(now-nextScan)>=0){
    adv->stop();
    if(server->getConnectedCount()) return;
    scanStart=now;
    const int n=WiFi.scanNetworks(true,true,true,150,0);
    if(n==WIFI_SCAN_RUNNING)scanning=true;
    else {WiFi.scanDelete();if(snapshotSeq)adv->start();nextScan=now+3000;}
  }
  if(scanning){
    const int n=WiFi.scanComplete();
    if(n!=WIFI_SCAN_RUNNING){
      const uint32_t duration=millis()-scanStart;
      
      uint16_t count=0;bool truncated=false;
      if(n>=0){
        for(int i=0;i<n;++i){
          const int ch=WiFi.channel(i);
          
          const uint8_t* mac=WiFi.BSSID(i);
          if(!mac||ch<1||ch>177)continue;
          DualAP a;memcpy(a.bssid,mac,6);a.channel=ch;
          a.rssi=(int8_t)constrain(WiFi.RSSI(i),-127,0);
          const String ssid=WiFi.SSID(i);snprintf(a.ssid,sizeof(a.ssid),"%s",ssid.c_str());
          if(!dualAPValid(a))continue;
          bool duplicate=false;for(unsigned j=0;j<count;++j)if(!memcmp(work[j].bssid,a.bssid,6)){duplicate=true;break;}
          if(duplicate)continue;
          if(count==DUAL_MAX_AP){truncated=true;continue;}
          work[count++]=a;
        }
        
      }
      WiFi.scanDelete();if(n>=0)publish(count,truncated,duration);else if(snapshotSeq)adv->start();scanning=false;nextScan=millis()+3000;
    }
  }
  delay(20);
}
