#include "array_protocol.h"
#include <WiFi.h>
#include <esp_wifi.h>
static NimBLEAdvertising* adv=nullptr;
static uint64_t nodeId=0;
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
static uint8_t assigned=0;
static uint32_t leaseAt=0;
static uint16_t lastAssignment=0;
static bool leaseSeen=false;
class Receiver:public NimBLEScanCallbacks{
 void onResult(const NimBLEAdvertisedDevice* d) override{
  ArrayMsg m;if(!decode(d,m)||m.kind!=2||m.id!=nodeId||m.slot<1||m.slot>3)return;
  portENTER_CRITICAL(&mux);
  const uint32_t now=millis();
  if(!leaseSeen||now-leaseAt>15000||(int16_t)(m.seq-lastAssignment)>0){
   assigned=m.slot;leaseAt=now;lastAssignment=m.seq;leaseSeen=true;
  }
  portEXIT_CRITICAL(&mux);
 }
} receiver;
static uint8_t currentSlot(){
 uint8_t s;portENTER_CRITICAL(&mux);s=leaseSeen&&millis()-leaseAt<15000?assigned:0;portEXIT_CRITICAL(&mux);return s;
}
void setup(){
 Serial.begin(115200);nodeId=ESP.getEfuseMac();
 WiFi.persistent(false);WiFi.mode(WIFI_STA);WiFi.setAutoReconnect(false);WiFi.disconnect(false,false);
 const bool band=esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO)==ESP_OK;
 if(!band){Serial.println("[COLLECTOR] AUTO BAND FAILED");return;}
 adv=startRadio("GRID-COLLECTOR",&receiver);
 Serial.println("[COLLECTOR] SINGLE NODE AUTO / 350ms / BLE ON");
 Serial.printf("[COLLECTOR] id=%012llX %s\n",(unsigned long long)nodeId,adv?"ONLINE":"INIT FAILED");
}
void loop(){
 if(!adv){delay(1000);return;}
 static uint32_t lastReport=0,nextScan=0,started=0;
 static bool scanning=false,bandReport=false;
 static uint16_t sequence=0,total=0,count24=0;
 uint32_t now=millis();uint8_t slot=currentSlot();
 if(scanning){
  int result=WiFi.scanComplete();
  if(result!=WIFI_SCAN_RUNNING){
   if(result>=0){
    uint16_t a=0,b=0,other=0;
    for(int i=0;i<result;++i){int ch=WiFi.channel(i);if(ch>=1&&ch<=14)++a;else if(ch>14&&ch<=177)++b;else ++other;}
    total=a+b;count24=a;++sequence;
    Serial.printf("[COLLECTOR] AUTO seq=%u raw=%d 2G=%u 5G=%u other=%u duration=%lu ms slot=%u\n",sequence,result,a,b,other,(unsigned long)(millis()-started),slot);
   }else{esp_wifi_scan_stop();Serial.printf("[COLLECTOR] scan failed=%d\n",result);}
   WiFi.scanDelete();scanning=false;nextScan=millis()+3000;
  }
 }
 if(!scanning&&slot&&(int32_t)(millis()-nextScan)>=0){
  started=millis();
  int result=WiFi.scanNetworks(true,true,true,350,0);
  if(result==WIFI_SCAN_RUNNING){scanning=true;Serial.println("[COLLECTOR] AUTO survey started");}
  else{WiFi.scanDelete();nextScan=millis()+3000;Serial.printf("[COLLECTOR] scan start failed=%d\n",result);}
 }
 if(now-lastReport>=500){
  lastReport=now;ArrayMsg m;m.kind=bandReport?3:1;m.id=nodeId;m.slot=slot;m.seq=sequence;m.count=bandReport?count24:total;
  if(!sendMsg(adv,m))Serial.println("[COLLECTOR] report advertise failed");
  bandReport=!bandReport;
 }
 delay(20);
}
