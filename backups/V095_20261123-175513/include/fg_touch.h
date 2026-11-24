#pragma once
#include <Arduino.h>
#include <SPI.h>

// Touch navigation intentionally needs no screen-coordinate calibration.
// A tap anywhere advances plugin pages; hold adjusts brightness.
namespace FGTouch {
  enum class Action : uint8_t { None, Tap, Hold, LongHold };
  bool begin();
  // V0.6: SD and touch share SPI host, never concurrently.
  bool beginStorageBus();
  void endStorageBus();
  SPIClass& storageSPI();
  Action tick();
}
