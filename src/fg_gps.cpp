#include "fg_gps.h"
#include <cstring>
namespace {
FGNmea::Parser parser;
uint32_t lastGpsByte=0;
#if FG_GPS_UART_ENABLED
uint32_t diagnosticStart=0, diagnosticLast=0, diagnosticBytes=0, diagnosticSentences=0;
char diagnosticLine[128]={};
unsigned diagnosticLength=0;
bool diagnosticCollect=false;
#endif
}
namespace FGGps {
void begin(){
#if FG_GPS_UART_ENABLED
  // Verified on hardware: NEO-6M TX -> CYD GPIO35. GPS RX not connected.
  Serial2.begin(9600,SERIAL_8N1,35,-1);
  diagnosticStart=diagnosticLast=millis();
  diagnosticBytes=diagnosticSentences=diagnosticLength=0;
  diagnosticCollect=false;
  Serial.println("[GPS TEST] raw UART diagnostic active for 120 seconds");
  Serial.println("[GPS] UART enabled RX=35 TX=disabled baud=9600");
#else
  Serial.println("[GPS] UART disabled for desk tests; no physical GPS required");
#endif
}
void tick(){
#if FG_GPS_UART_ENABLED
  // Bounded work per loop iteration; never block passive scanning.
  const uint32_t now=millis();
  const bool diagnostic=(uint32_t)(now-diagnosticStart)<120000UL;
  for(unsigned i=0;i<192 && Serial2.available();i++){
    const int raw=Serial2.read();
    if(raw<0)break;
    const char c=(char)raw;
    parser.feed(c,now);
    lastGpsByte=now;
    if(!diagnostic)continue;
    ++diagnosticBytes;
    if(c=='
#endif
}
FGNmea::Fix snapshot(){return parser.fix();}
bool hasFreshFix(){return parser.fresh(millis());}
bool receiving(){return lastGpsByte!=0 && (uint32_t)(millis()-lastGpsByte)<5000UL;}
}
){diagnosticCollect=true;diagnosticLength=0;}
    if(!diagnosticCollect)continue;
    if(c=='\n'){
      diagnosticLine[diagnosticLength]=0;
      ++diagnosticSentences;
      // Only status/fix-quality sentences without position coordinates are echoed.
      if(diagnosticLength>=6 && (strncmp(diagnosticLine+3,"GSV",3)==0 || strncmp(diagnosticLine+3,"GSA",3)==0))
        Serial.printf("[GPS RAW] %s\n",diagnosticLine);
      diagnosticCollect=false;
    } else if(c!='\r'){
      if(diagnosticLength+1<sizeof(diagnosticLine))diagnosticLine[diagnosticLength++]=c;
      else diagnosticCollect=false;
    }
  }
  if(diagnostic && (uint32_t)(now-diagnosticLast)>=5000UL){
    diagnosticLast=now;
    Serial.printf("[GPS TEST] bytes=%lu sentences=%lu receiving=%s fresh_fix=%s RX_level=%d\n",
      (unsigned long)diagnosticBytes,(unsigned long)diagnosticSentences,
      receiving()?"YES":"NO",hasFreshFix()?"YES":"NO",digitalRead(35));
  }
#endif
}
FGNmea::Fix snapshot(){return parser.fix();}
bool hasFreshFix(){return parser.fresh(millis());}
bool receiving(){return lastGpsByte!=0 && (uint32_t)(millis()-lastGpsByte)<5000UL;}
}
