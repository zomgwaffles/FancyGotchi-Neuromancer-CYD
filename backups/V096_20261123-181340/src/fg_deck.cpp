#include "fg_deck.h"
#include <Preferences.h>
#include <cstring>
#include <cmath>
namespace {
 char deviceName[21] = "CASE";
 bool validName(const char* s, char* out) {
   if (!s) return false;
   size_t len = strlen(s);
   if (len < 1 || len > 16) return false;
   for (size_t i=0;i<len;++i) {
     unsigned char c=(unsigned char)s[i];
     if (!((c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_'||c=='.'||c=='@')) return false;
     out[i]=(char)c;
   }
   out[len]=0;
   return true;
 }
}
namespace FGDeck {
 void begin() {
   Preferences p;
   if (p.begin("fg-deck", true)) {
     String saved = p.getString("name", "CASE"); p.end();
     char clean[21];
     saved.toUpperCase();
     if (validName(saved.c_str(),clean)) { strcpy(deviceName, clean); }
   }
   Serial.printf("[DECK] name=%s\n", deviceName);
 }
 const char* name(){return deviceName;}
 bool setName(const char* value){
   char clean[21]; if (!validName(value,clean)) return false;
   Preferences p; if(!p.begin("fg-deck",false)) return false;
   size_t written=p.putString("name",clean); p.end();
   if(written==0) return false;
   strcpy(deviceName,clean);
   Serial.printf("[DECK] name updated=%s\n",deviceName);
   return true;
 }
 uint32_t uptimeSeconds(){return millis()/1000UL;}
 float temperatureC(){
   // Arduino-ESP32 temperatureRead() measures the internal chip sensor.
   float c=temperatureRead();
   return (isfinite(c) && c >= -40.f && c <= 125.f) ? c : NAN;
 }
 bool temperatureAvailable(){return isfinite(temperatureC());}
}
