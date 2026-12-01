#pragma once
#include <Arduino.h>

// FancyGotchi CYD passive core V0.6. Passive EAPOL observations; no injection.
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
  uint32_t eapolObserved = 0;
  uint32_t sampleDrops = 0;
  uint32_t apPersistenceDrops = 0;
  bool running = false;
};

// Bounded 802.11 sample of observed EAPOL traffic, not a verified handshake.
constexpr uint16_t FG_CAPTURE_SNAPLEN = 384;
struct FGPacketSample {
  uint32_t gpsEpoch;
  uint32_t uptimeMs;
  uint16_t originalLength;
  uint16_t savedLength;
  int8_t rssi;
  uint8_t channel;
  uint8_t frame[FG_CAPTURE_SNAPLEN];
};
// Public metadata snapshot, not association proof. Oldest entries may be evicted
// when the bounded AP registry fills up; ages are elapsed seconds since last seen.
struct FGAccessPoint {
  uint8_t bssid[6];
  char ssid[33];
  int8_t rssi;
  uint8_t channel;
  uint32_t ageSeconds;
  bool active;
  bool openNetwork = false;
};
struct FGRFChannel {uint32_t frames=0, beacons=0, probes=0, disconnects=0, dwellMs=0; int32_t rssiSum=0;};
struct FGRFView {FGRFChannel channel[11]; uint32_t elapsedMs=0, alerts=0, lastAlertMs=0; bool paused=false;};
namespace FGCore {
  FGRFView rfView();
  // Main-loop only, local cache; callback must not mutate the cache.
  void visitActiveAccessPoints(void (*visitor)(const FGAccessPoint&,void*),void* context);
  // Copy up to `capacity` APs in descending RSSI order; no dynamic allocation.
  // Called from the main loop, NOT from the Wi-Fi callback.
  size_t copyAccessPoints(FGAccessPoint* out, size_t capacity, bool activeOnly, bool locationOnly=false);
  void enableSamples(bool enabled);
  void setGpsLoggingAllowed(bool allowed);
  bool popSample(FGPacketSample& out);
  bool peekDiscoveredAP(FGAccessPoint& out);
  void consumeDiscoveredAP();
  bool begin();
  void tick();              // Must be called from Arduino loop, never ISR.
  void setChannelMask(uint16_t mask);
  uint16_t channelMask();
  void setHopInterval(uint16_t ms);
  uint16_t hopInterval();
  void setHopPaused(bool paused);
  bool setOffline(bool offline);
  bool offline();
  bool hopPaused();
  FGSnapshot snapshot();   // Copy of most recent counters.
}
