#pragma once
#include <Arduino.h>
#include "fg_core.h"
namespace FGWardrive {
struct Status {
 bool simulated=false;
 bool validFix=false; // NEVER true for simulation
 double latitude=0, longitude=0;
 uint32_t observations=0;
 uint32_t errors=0;
};
void begin();
void tick(const FGSnapshot& radio);
void toggleSimulation();
Status status();
}
