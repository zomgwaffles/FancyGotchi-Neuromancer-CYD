#include "fg_gps.h"
namespace { FGNmea::Parser parser; uint32_t lastGpsByte=0; }
namespace FGGps {
void begin(){
#if FG_GPS_UART_ENABLED
  // Verified on hardware: NEO-6M TX -> CYD GPIO35. GPS RX not connected.
  Serial2.begin(9600,SERIAL_8N1,35,-1);
  Serial.println("[GPS] UART enabled RX=35 TX=disabled baud=9600");
#else
  Serial.println("[GPS] UART disabled for desk tests; no physical GPS required");
#endif
}
void tick(){
#if FG_GPS_UART_ENABLED
  // Bounded work per loop iteration; never block passive scanning.
  for(unsigned i=0;i<192 && Serial2.available();i++){const uint32_t now=millis();parser.feed((char)Serial2.read(),now);lastGpsByte=now;}
#endif
}
FGNmea::Fix snapshot(){return parser.fix();}
bool hasFreshFix(){return parser.fresh(millis());}
bool receiving(){return lastGpsByte!=0 && (uint32_t)(millis()-lastGpsByte)<5000UL;}
}
