#include <Arduino.h>
#include <WiFi.h>
#include <esp_wifi.h>

// Standalone passive RF diagnostic. No BLE, association, or packet capture.
static bool ready=false;
static uint8_t phase=0;
static const char* names[]={"AUTO","2.4 GHz","5 GHz"};
void setup(){
  Serial.begin(115200);
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(false);
  WiFi.disconnect(false,false);
  ready=true;
  Serial.println("[RF TEST] standalone passive scan / BLE OFF");
}
void loop(){
  if(!ready){delay(1000);return;}
  const wifi_band_mode_t modes[]={WIFI_BAND_MODE_AUTO,WIFI_BAND_MODE_2G_ONLY,WIFI_BAND_MODE_5G_ONLY};
  esp_err_t err=esp_wifi_set_band_mode(modes[phase]);
  Serial.printf("[RF TEST] band=%s config=%s\n",names[phase],esp_err_to_name(err));
  if(err==ESP_OK){
    uint32_t start=millis();
    int n=WiFi.scanNetworks(false,true,true,350,0);
    uint16_t counts[178]={};
    unsigned ap24=0,ap5=0,other=0;
    if(n>=0){
      for(int i=0;i<n;++i){
        int ch=WiFi.channel(i);
        if(ch>=1&&ch<=177)++counts[ch];
        if(ch>=1&&ch<=14)++ap24;
        else if(ch>14&&ch<=177)++ap5;
        else ++other;
      }
      Serial.printf("[RF TEST] band=%s raw=%d 2G=%u 5G=%u other=%u duration=%lu ms\n",names[phase],n,ap24,ap5,other,(unsigned long)(millis()-start));
      for(int ch=1;ch<=177;++ch)if(counts[ch])Serial.printf("[RF TEST] CH=%d AP=%u\n",ch,counts[ch]);
    }else Serial.printf("[RF TEST] scan failed=%d\n",n);
    WiFi.scanDelete();
  }
  phase=(phase+1)%3;
  delay(3000);
}
