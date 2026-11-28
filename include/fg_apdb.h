#pragma once
#include <Arduino.h>
namespace FGAPDB {
struct Status {
  uint32_t uniqueCommitted=0;
  uint32_t recordsCommitted=0;
  uint32_t newThisBoot=0;
  uint32_t openNewThisBoot=0;
  uint32_t ioErrors=0;
  uint32_t queueDrops=0;
  uint32_t intelLevels[5]={};
  uint32_t intelDrops=0;
  bool intelScopeConfigured=false;
  bool intelReady=false;
  bool intelFault=false;
  bool mounted=false;
  bool fault=false;
};
void begin();
void tick();
void setGpsLoggingAllowed(bool allowed);
// Main-loop only; non-authorized BSSIDs are ignored.
void observeIntel(const uint8_t bssid[6], uint8_t level);
bool intelAuthorized(const uint8_t bssid[6]);
struct BrowserRow { char ssid[33]; uint8_t bssid[6]; int8_t rssi; uint8_t channel; uint8_t level; };
bool browse(uint32_t offset, BrowserRow* out, size_t capacity, size_t& count, uint32_t& total);
Status status();
}
