#include "array_protocol.h"
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_random.h>
static NimBLEAdvertising* adv=nullptr;
static uint64_t nodeId=0;
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
static uint8_t assigned=0;
static uint32_t leaseAt=0;
static uint16_t lastAssignment=0,ackSeq=0,ackCount=0;
static bool leaseSeen=false,ackSeen=false;
static uint32_t ackRx=0;
static uint8_t records[RECORD_CAP][RECORD_BYTES];
class Receiver:public NimBLEScanCallbacks{
 void onResult(const NimBLEAdvertisedDevice* d) override{
  ArrayMsg m;if(!decode(d,m)||m.id!=nodeId||m.slot!=1)return;
  portENTER_CRITICAL(&mux);
  const uint32_t now=millis();
  if(m.kind==2&&(!leaseSeen||now-leaseAt>15000||(int16_t)(m.seq-lastAssignment)>0)){
   assigned=m.slot;leaseAt=now;lastAssignment=m.seq;leaseSeen=true;
  }
  if(m.kind==10&&leaseSeen&&now-leaseAt<15000&&m.slot==assigned){
   ackSeq=m.seq;ackCount=m.count;ackSeen=true;++ackRx;
  }
  portEXIT_CRITICAL(&mux);
 }
} receiver;
void setup(){
 Serial.begin(115200);nodeId=ESP.getEfuseMac();
 WiFi.persistent(false);WiFi.mode(WIFI_STA);WiFi.setAutoReconnect(false);WiFi.disconnect(false,false);
 if(esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO)!=ESP_OK){Serial.println("[COLLECTOR] AUTO BAND FAILED");return;}
 adv=startRadio("GRID-COLLECTOR",&receiver);
 Serial.println("[COLLECTOR] RECORD DIAG / AUTO");
 Serial.printf("[COLLECTOR] id=%012llX %s\n",(unsigned long long)nodeId,adv?"ONLINE":"INIT FAILED");
}
void loop(){
 if(!adv){delay(1000);return;}
 static uint32_t lastReport=0,nextScan=0,started=0,transferAt=0;
 static bool scanning=false,transferring=false;
 static uint16_t sequence=0,seed=(uint16_t)esp_random(),total=0,count24=0,index=0;
 static uint8_t fragment=0,turn=0;
 static uint32_t tx=0,fail=0,printAt=0;
 uint32_t now=millis();uint8_t slot;uint16_t aseq,acount;bool hasAck;uint32_t rx;
 portENTER_CRITICAL(&mux);
 slot=leaseSeen&&now-leaseAt<15000?assigned:0;aseq=ackSeq;acount=ackCount;hasAck=ackSeen;rx=ackRx;
 portEXIT_CRITICAL(&mux);
 if(scanning){
  int result=WiFi.scanComplete();
  if(result!=WIFI_SCAN_RUNNING){
   if(result>=0){
    total=0;count24=0;unsigned invalid=0,omitted=0;
    for(int i=0;i<result;++i){
     int ch=WiFi.channel(i);const uint8_t* bssid=WiFi.BSSID(i);
     if(!bssid||ch<1||ch>177){++invalid;continue;}
     if(total>=RECORD_CAP){++omitted;continue;}
     uint8_t* row=records[total++];memset(row,0,RECORD_BYTES);
     memcpy(row,bssid,6);row[6]=(uint8_t)ch;
     int32_t rss=WiFi.RSSI(i);if(rss<-128)rss=-128;if(rss>127)rss=127;
     row[7]=(uint8_t)(int8_t)rss;
     String ssid=WiFi.SSID(i);size_t len=ssid.length();if(len>32)len=32;
     memcpy(row+8,ssid.c_str(),len);
     if(ch<=14)++count24;
    }
    if(++seed==0)++seed;sequence=seed;index=0;fragment=0;turn=0;
    portENTER_CRITICAL(&mux);ackSeen=false;portEXIT_CRITICAL(&mux);
    transferring=true;transferAt=millis();
    Serial.printf("[COLLECTOR] survey=%u raw=%d retained=%u 2G=%u 5G=%u omitted=%u invalid=%u duration=%lu ms\n",sequence,result,total,count24,total-count24,omitted,invalid,(unsigned long)(millis()-started));
   }else{esp_wifi_scan_stop();Serial.printf("[COLLECTOR] scan failed=%d\n",result);}
   WiFi.scanDelete();scanning=false;nextScan=millis()+3000;
  }
 }
 if(transferring){
  if(hasAck&&aseq==sequence&&acount<=total&&acount>=index){
   if(acount>index){index=acount;fragment=0;}
   if(index==total){
    transferring=false;nextScan=millis()+3000;
    Serial.printf("[COLLECTOR] transfer ACK survey=%u records=%u/%u\n",sequence,index,total);
   }
  }
  if(transferring&&millis()-transferAt>=300000){
   transferring=false;nextScan=millis()+3000;
   Serial.printf("[COLLECTOR] transfer TIMEOUT survey=%u records=%u/%u\n",sequence,index,total);
  }
 }
 if(!scanning&&!transferring&&slot&&(int32_t)(millis()-nextScan)>=0){
  started=millis();int result=WiFi.scanNetworks(true,true,true,350,0);
  if(result==WIFI_SCAN_RUNNING){scanning=true;Serial.println("[COLLECTOR] AUTO survey started");}
  else{WiFi.scanDelete();nextScan=millis()+3000;Serial.printf("[COLLECTOR] scan start failed=%d\n",result);}
 }
 if(now-lastReport>=500){
  lastReport=now;ArrayMsg m;m.id=nodeId;m.slot=slot;m.seq=sequence;
  uint64_t context=0;
  if(transferring&&slot&&index<total){
   if(turn==0){m.kind=1;m.count=total;}
   else if(turn==1){m.kind=3;m.count=count24;}
   else{m.kind=4+fragment;m.count=index;memcpy(&m.id,records[index]+fragment*8,8);context=nodeId;fragment=(fragment+1)%5;}
   turn=(turn+1)%7;
  }else{
   m.kind=(turn&1)?3:1;m.count=m.kind==3?count24:total;turn=(turn+1)%2;
  }
  const bool sent=sendMsg(adv,m,context);
  if(recordKind(m.kind)){if(sent)++tx;else ++fail;}
  if(!sent)Serial.println("[COLLECTOR] report advertise failed");
 }
 if(now-printAt>=5000){
  printAt=now;
  Serial.printf("[C DIAG] survey=%u slot=%u transfer=%u index=%u/%u frag_tx=%lu frag_fail=%lu ack_rx=%lu ack_seq=%u ack_count=%u\n",sequence,slot,transferring,index,total,(unsigned long)tx,(unsigned long)fail,(unsigned long)rx,aseq,acount);
 }
 delay(20);
}
