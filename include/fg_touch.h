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
  Action tick(int16_t fastHeaderMaxY = -1);
  bool rawPoint(int16_t& x, int16_t& y); // most recent stylus position on tap
  bool calibrated();
  bool setCalibration(int16_t rawX1, int16_t rawY1, int16_t rawX2, int16_t rawY2);
  bool screenPoint(int16_t& x, int16_t& y); // 320x240 coordinates after calibration
}
