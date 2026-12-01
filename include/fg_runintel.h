#pragma once
#include <Arduino.h>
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
}
