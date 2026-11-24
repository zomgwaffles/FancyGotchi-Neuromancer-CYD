#include "fg_clock.h"
#include <cstdio>
namespace {
 bool hasTime=false;
 uint32_t setAt=0;
 uint32_t baseline=0;
}
namespace FGClock {
 bool set(uint8_t hour,uint8_t minute,uint8_t second){
   if(hour>23||minute>59||second>59)return false;
   baseline=hour*3600UL+minute*60UL+second;
   setAt=millis();hasTime=true;
   Serial.printf("[CLOCK] time set %02u:%02u:%02u (not RTC backed)\n",hour,minute,second);
   return true;
 }
 bool valid(){return hasTime;}
 uint32_t secondTick(){return hasTime?(baseline+(uint32_t)(millis()-setAt)/1000UL)%86400UL:UINT32_MAX;}
 void text(char out[9]){
   if(!hasTime){snprintf(out,9,"--:--:--");return;}
   uint32_t s=secondTick();
   snprintf(out,9,"%02lu:%02lu:%02lu",(unsigned long)(s/3600),
         (unsigned long)((s/60)%60),(unsigned long)(s%60));
 }
}
