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
  bool running = false;
};

namespace FGCore {
  bool begin();
  void tick();              // Must be called from Arduino loop, never ISR.
  FGSnapshot snapshot();   // Copy of most recent counters.
}
