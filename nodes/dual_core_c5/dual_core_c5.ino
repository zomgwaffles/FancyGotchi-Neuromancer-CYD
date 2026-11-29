// C5 passive Wi-Fi survey and authenticated, bounded GATT record transfer.
#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <Preferences.h>
#include <NimBLEDevice.h>
#include "fg_dual_survey.h"
static NimBLEAdvertising* adv=nullptr;
static NimBLEServer* server=nullptr;
static NimBLECharacteristic* reply=nullptr;
static DualReport report;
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
  if(value.size()!=sizeof(req))return;
  memcpy(&req,value.data(),sizeof(req));
  if(req.magic!=0xa1||req.version!=1||req.epoch!=report.epoch||!req.nonce||
      req.offset%DUAL_PAGE_AP||!dualSurveyVerify(req))return;
  portENTER_CRITICAL(&surveyMux);
  const bool match=snapshotSeq && req.seq==snapshotSeq && req.offset<=snapshotCount;
  if(match){
    page.epoch=report.epoch;page.seq=snapshotSeq;page.nonce=req.nonce;
    page.ageMs=millis()-snapshotEnd;page.durationMs=snapshotDuration;
    page.total=snapshotCount;page.offset=req.offset;page.truncated=snapshotTruncated;
    page.count=min((unsigned)DUAL_PAGE_AP,(unsigned)(snapshotCount-req.offset));
    for(unsigned i=0;i<page.count;++i)page.ap[i]=snapshot[req.offset+i];
  }
  portEXIT_CRITICAL(&surveyMux);
  if(match && dualSurveySign(page))reply->setValue(reinterpret_cast<const uint8_t*>(&page),sizeof(page));
 }
} requestHandler;
class ServerHandler:public NimBLEServerCallbacks {
 void onDisconnect(NimBLEServer*,NimBLEConnInfo&,int) override {
  const uint8_t invalid=0;if(reply)reply->setValue(&invalid,1);
 }
} serverHandler;
static void publish(uint16_t count,bool truncated,uint32_t duration){
  ++report.seq;
  portENTER_CRITICAL(&surveyMux);
  snapshotSeq=(report.flags&1)?report.seq:0;
  snapshotCount=count;snapshotEnd=millis();snapshotDuration=duration;
  snapshotTruncated=truncated;
  memcpy(snapshot,work,count*sizeof(DualAP));
  portEXIT_CRITICAL(&surveyMux);
  if(!dualSign(report))return;
  NimBLEAdvertisementData data;
  if(!data.setFlags(0x06)||!data.setManufacturerData(reinterpret_cast<const uint8_t*>(&report),sizeof(report)))return;
  adv->stop();
  if(!adv->setAdvertisementData(data)||(!server->getConnectedCount()&&!adv->start())){
    Serial.println("[C5] advertise failed");return;
  }
  Serial.printf("[C5] survey=%lu valid=%u 2G=%u 5G=%u records=%u truncated=%u duration=%lu ms\n",
    (unsigned long)report.seq,report.flags&1,report.ap24,report.ap5,count,truncated,(unsigned long)duration);
}
void setup(){
  Serial.begin(115200);
  if(!FG_DUAL_KEY_READY){Serial.println("[C5] Missing local pairing key; no transmission");return;}
  Preferences prefs;
  if(!prefs.begin("dualcore",false)){Serial.println("[C5] epoch storage failed");return;}
  report.epoch=prefs.getUInt("epoch",0)+1;
  if(!report.epoch||prefs.putUInt("epoch",report.epoch)!=sizeof(uint32_t)){prefs.end();Serial.println("[C5] epoch write failed");return;}
  prefs.end();
  WiFi.persistent(false);WiFi.mode(WIFI_STA);WiFi.setAutoReconnect(false);
  WiFi.disconnect(false,false);
  bandOk=esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO)==ESP_OK;
  if(!NimBLEDevice::init("C5-01")){Serial.println("[C5] BLE init failed");return;}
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
  running=true;report.flags=bandOk?2:0;publish(0,false,0);
}
void loop(){
  if(!running){delay(1000);return;}
  const uint32_t now=millis();
  // Retain the last survey while a client is retrieving pages.
  if(!scanning && !server->getConnectedCount() && (int32_t)(now-nextScan)>=0){
    scanStart=now;
    const int n=WiFi.scanNetworks(true,true,true,120,0);
    if(n==WIFI_SCAN_RUNNING)scanning=true;
    else {WiFi.scanDelete();report.flags=bandOk?2:0;report.ap24=report.ap5=0;publish(0,false,0);nextScan=now+8000;}
  }
  if(scanning){
    const int n=WiFi.scanComplete();
    if(n!=WIFI_SCAN_RUNNING){
      const uint32_t duration=millis()-scanStart;
      report.ap24=report.ap5=0;report.flags=bandOk?2:0;
      uint16_t count=0;bool truncated=false;
      if(n>=0){
        for(int i=0;i<n;++i){
          const int ch=WiFi.channel(i);
          if(ch>=1&&ch<=14)++report.ap24;else if(ch>14)++report.ap5;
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
        report.flags|=1;
      }
      WiFi.scanDelete();publish(count,truncated,duration);scanning=false;nextScan=millis()+8000;
    }
  }
  delay(20);
}
