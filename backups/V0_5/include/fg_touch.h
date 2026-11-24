#pragma once
#include <Arduino.h>

// Touch navigation intentionally needs no screen-coordinate calibration.
// A tap anywhere advances plugin pages; hold adjusts brightness.
namespace FGTouch {
  enum class Action : uint8_t { None, Tap, Hold };
  bool begin();
  Action tick();
}
