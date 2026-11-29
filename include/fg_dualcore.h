#pragma once
#include <Arduino.h>
namespace FGDualCore {
struct Status { bool enabled=false, ready=false; uint32_t count=0, lastSeen=0; int rssi=0; bool keyReady=false, verified=false, scanOk=false, dualBand=false; uint16_t ap24=0, ap5=0; uint32_t reports=0, reportAt=0; };
void begin();
bool autoEnabled();
bool setAutoEnabled(bool on);
void maintain(bool allowed);
void start();
void stop();
void tick();
Status status();
}
