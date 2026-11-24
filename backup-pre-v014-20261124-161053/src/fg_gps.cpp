#include "fg_gps.h"
namespace { FGNmea::Parser parser; }
namespace FGGps {
void begin(){
#if FG_GPS_UART_ENABLED
  // GPS TX -> GPIO22 (CYD UART RX). No GPS RX connection needed.
  Serial2.begin(9600,SERIAL_8N1,22,27);
  Serial.println("[GPS] UART enabled RX=22 TX=27 baud=9600");
#else
  Serial.println("[GPS] UART disabled for desk tests; no physical GPS required");
#endif
}
void tick(){
#if FG_GPS_UART_ENABLED
  // Bounded work per loop iteration; never block passive scanning.
  for(unsigned i=0;i<192 && Serial2.available();i++)parser.feed((char)Serial2.read(),millis());
#endif
}
FGNmea::Fix snapshot(){return parser.fix();}
bool hasFreshFix(){return parser.fresh(millis());}
}
