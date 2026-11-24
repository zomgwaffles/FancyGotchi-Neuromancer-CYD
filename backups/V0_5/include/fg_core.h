#pragma once
#include <Arduino.h>

// FancyGotchi CYD passive monitor core, V0.3.
// Collects metadata only; no frame payloads, injection, deauth or PCAP.
struct FGSnapshot {
  uint16_t activeAPs = 0;
  uint16_t uniqueAPs = 0;
  uint16_t activeStations = 0;
  uint16_t uniqueStations = 0;
  uint16_t newAPs = 0;
  int16_t strongestRSSI = -100;
  uint32_t frames = 0;
  uint32_t beacons = 0;
  uint32_t dropped = 0;
  uint8_t channel = 1;
  uint32_t probeResponses = 0;
  uint32_t dataFrames = 0;
  uint32_t discoveries = 0;
  char strongestSSID[33] = {};
  uint8_t strongestChannel = 0;
  bool running = false;
};

namespace FGCore {
  bool begin();
  void tick();              // Must be called from Arduino loop, never ISR.
  void setHopInterval(uint16_t ms);
  uint16_t hopInterval();
  FGSnapshot snapshot();   // Copy of most recent counters.
}
