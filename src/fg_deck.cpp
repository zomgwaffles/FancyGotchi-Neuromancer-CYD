#include "fg_deck.h"
#include <Preferences.h>
#include <cstring>
#include <cmath>
namespace {
 char deviceName[21] = "CASE";
 char operatorId[21] = "OPERATOR";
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
     String saved = p.getString("name", "CASE");
     String operatorSaved = p.getString("operator", "OPERATOR"); p.end();
     operatorSaved.toUpperCase(); char cleanOperator[21];
     if (validName(operatorSaved.c_str(),cleanOperator)) strcpy(operatorId,cleanOperator);
     char clean[21];
     saved.toUpperCase();
     if (validName(saved.c_str(),clean)) { strcpy(deviceName, clean); }
   }
   Serial.printf("[DECK] operator=%s name=%s\n", operatorId, deviceName);
 }
 const char* name(){return deviceName;}
 const char* operatorName(){return operatorId;}
 bool setOperatorName(const char* value){
   char clean[21]; if (!validName(value,clean)) return false;
   Preferences p; if(!p.begin("fg-deck",false)) return false;
   size_t written=p.putString("operator",clean);p.end();
   if(!written)return false;
   strcpy(operatorId,clean);Serial.printf("[DECK] operator updated=%s\n",operatorId);return true;
 }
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
