#pragma once
#include <Arduino.h>
#include "fg_ghost_enroll.h"
namespace FGRunIntel {
struct Status { uint32_t wifi=0, ble=0, lifetimeBLE=0, errors=0, drops=0; bool bleReady=false, lifetimeKnown=false, bleLimited=false; };
void begin();
bool start();
void stop();
void suspend();
void resume();
void tick();
uint32_t epoch();
bool observeWiFi(const uint8_t* mac);
Status status();
// Main-loop calls, while the run is stopped. Results are valid only on success.
bool readOwned(FGGhostEnroll::Key* out,size_t& count);
bool changeOwned(const FGGhostEnroll::Key& key,bool add,FGGhostEnroll::Key* out,size_t& count);
}
