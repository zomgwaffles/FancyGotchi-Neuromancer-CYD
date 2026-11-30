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
 Serial.printf("[COLLECTOR] id=%012llX %s\n",(unsigned long long)nodeId,adv?"ONLINE":"INIT FAILED");
}
void loop(){
 if(!adv){delay(1000);return;}
 static uint32_t lastReport=0,nextScan=0;
 static uint8_t slot=0,index=0;static bool scanning=false;
 static uint16_t sequence=0,sweepCount=0,lastCount=0;
 uint32_t now=millis();uint8_t s=currentSlot();
 if(s!=slot){
  if(scanning){esp_wifi_scan_stop();WiFi.scanDelete();scanning=false;}
  slot=s;index=0;sweepCount=0;lastCount=0;
  Serial.printf("[COLLECTOR] assigned slot=%u\n",slot);
 }
 size_t n=0;const uint8_t* list=channels(slot,n);
 if(scanning){
  int result=WiFi.scanComplete();
  if(result!=WIFI_SCAN_RUNNING){
   if(result>=0){
    uint16_t count=0;for(int i=0;i<result;++i)if(WiFi.channel(i)==list[index])++count;
    sweepCount+=count;
    Serial.printf("[COLLECTOR] slot=%u CH=%u AP=%u\n",slot,list[index],count);
   }else Serial.printf("[COLLECTOR] CH=%u scan failed=%d\n",list[index],result);
   WiFi.scanDelete();scanning=false;
   if(++index>=n){index=0;lastCount=sweepCount;sweepCount=0;++sequence;}
   nextScan=millis()+100;
  }
 }
 if(!scanning&&n&&(int32_t)(now-nextScan)>=0){
  int result=WiFi.scanNetworks(true,true,true,120,list[index]);
  if(result==WIFI_SCAN_RUNNING)scanning=true;
  else{WiFi.scanDelete();Serial.printf("[COLLECTOR] CH=%u start failed=%d\n",list[index],result);index=(index+1)%n;nextScan=now+500;}
 }
 if(now-lastReport>=1000){
  lastReport=now;ArrayMsg m;m.kind=1;m.id=nodeId;m.slot=slot;m.seq=sequence;m.count=lastCount;
  if(!sendMsg(adv,m))Serial.println("[COLLECTOR] report advertise failed");
 }
 delay(20);
}
