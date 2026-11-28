// C5 coprocessor: passive AP survey, authenticated aggregate BLE broadcasts.
#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>
#include <Preferences.h>
#include <NimBLEDevice.h>
#include "fg_dual_protocol.h"
static NimBLEAdvertising* adv=nullptr;
static DualReport report;
static uint32_t nextScan=0;
static bool scanning=false, bandOk=false, running=false;
static void publish(){
  ++report.seq;
  if(!dualSign(report))return;
  NimBLEAdvertisementData data;
  if(!data.setFlags(0x06)||!data.setManufacturerData(reinterpret_cast<const uint8_t*>(&report),sizeof(report)))return;
  adv->stop();
  if(!adv->setAdvertisementData(data)||!adv->start()){Serial.println("[C5] advertise failed");return;}
  Serial.printf("[C5] survey=%lu valid=%u autoBand=%u 2G=%u 5G=%u\n",(unsigned long)report.seq,report.flags&1,!!(report.flags&2),report.ap24,report.ap5);
}
void setup(){
  Serial.begin(115200);
  if(!FG_DUAL_KEY_READY){Serial.println("[C5] Missing local pairing key; no transmission");return;}
  Preferences prefs;
  if(!prefs.begin("dualcore",false)){Serial.println("[C5] epoch storage failed");return;}
  report.epoch=prefs.getUInt("epoch",0)+1;
  if(!report.epoch||prefs.putUInt("epoch",report.epoch)!=sizeof(uint32_t)){prefs.end();Serial.println("[C5] epoch write failed");return;}
  prefs.end();
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);
  WiFi.disconnect(false,false);
  bandOk=esp_wifi_set_band_mode(WIFI_BAND_MODE_AUTO)==ESP_OK;
  if(!NimBLEDevice::init("C5-01")){Serial.println("[C5] BLE init failed");return;}
  adv=NimBLEDevice::getAdvertising();
  if(!adv)return;
  adv->setConnectableMode(BLE_GAP_CONN_MODE_NON);
  adv->setMinInterval(320);adv->setMaxInterval(480);
  running=true;
  report.flags=bandOk?2:0;publish();
}
void loop(){
  if(!running){delay(1000);return;}
  const uint32_t now=millis();
  if(!scanning && (int32_t)(now-nextScan)>=0){
    const int n=WiFi.scanNetworks(true,true,true,120,0);
    if(n==WIFI_SCAN_RUNNING)scanning=true;
    else {WiFi.scanDelete();report.flags=bandOk?2:0;report.ap24=report.ap5=0;publish();nextScan=now+8000;}
  }
  if(scanning){
    const int n=WiFi.scanComplete();
    if(n!=WIFI_SCAN_RUNNING){
      report.ap24=report.ap5=0;report.flags=bandOk?2:0;
      if(n>=0){for(int i=0;i<n;++i){int ch=WiFi.channel(i);if(ch>=1&&ch<=14)++report.ap24;else if(ch>14)++report.ap5;}report.flags|=1;}
      WiFi.scanDelete();publish();scanning=false;nextScan=millis()+8000;
    }
  }
  delay(20);
}
