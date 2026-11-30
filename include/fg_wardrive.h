#pragma once
#include <Arduino.h>
#include "fg_core.h"
namespace FGWardrive {
struct Status {
 bool simulated=false;
 bool validFix=false; // never true for simulated data
 bool decisionPending=false; // stopped run awaiting CSV save/discard
 bool logging=false; // session remains open during HOLD
 bool suspended=false;
 bool gpsFault=false; // sustained GPS loss during active run
 bool gpsLoggingAllowed=false;
 uint32_t warningSequence=0;
 uint8_t warning=0; // 1 denied, 2 lost, 3 restored, 4 link blocked

 double latitude=0, longitude=0;
 uint8_t satellites=0;
 float speedKph=0;
 uint32_t observations=0; // successfully written WiGLE AP rows for this run
 uint32_t realObservations=0;
 uint32_t newAPs=0;
 uint32_t fourWayCaptures=0; // complete saved exchanges during current/last GRID run
 uint32_t lifetimeRuns=0;
 uint64_t lifetimeCAP=0;
 uint64_t lifetimeElapsedMs=0;
 uint32_t elapsedMs=0; // elapsed wall time of current/most recent real run
 uint32_t errors=0;
};
void begin();
void tick(const FGSnapshot& radio);
void checkGps();
void setStandaloneTools(bool enabled);
void notifyWebBlocked();
void toggleSimulation();
void toggleRealSession(); // start/stop; GPS fix required for CSV rows
bool finishRun(bool save);
Status status();
}
