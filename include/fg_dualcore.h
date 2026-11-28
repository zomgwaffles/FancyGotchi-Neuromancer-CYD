#pragma once
#include <Arduino.h>
namespace FGDualCore {
struct Status { bool enabled=false, ready=false; uint32_t count=0, lastSeen=0; int rssi=0; };
void start();
void stop();
void tick();
Status status();
}
