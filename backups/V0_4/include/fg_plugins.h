#pragma once
#include <Arduino.h>
#include "fg_core.h"

struct FGPluginView {
  char title[24];
  char line1[32];
  char line2[32];
};

namespace FGPlugins {
  void begin();
  void next();                   // Persists selected page in NVS.
  void cycleBrightness();        // USB-powered CYD; saves preferred backlight level.
  uint8_t page();
  uint8_t brightnessPercent();
  FGPluginView render(const FGSnapshot& snapshot);
}
