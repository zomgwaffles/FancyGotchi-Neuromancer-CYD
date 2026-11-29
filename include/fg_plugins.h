#pragma once
#include <Arduino.h>
#include "fg_core.h"

struct FGPluginView {
  char title[24];
  char line1[32];
  char line2[32];
  char line3[32];
};

namespace FGPlugins {
  void begin();
  void next();
  void nextIntelAP();
  void openSettings();
  void settingsNext();
  void closeSettings();
  bool consumeKeyboardRequest();
  bool applySetting(uint8_t category,uint8_t option);
  bool settingsHold(); // Returns true if display mode changed.
  bool inSettings();
  uint8_t settingsSelection();
  uint16_t hopMs();
  const char* hopMode();
  uint16_t channelsMask();
  bool channelEnabled(uint8_t channel);
  void toggleChannel(uint8_t channel);
  void nextHopInterval();
  bool configureRadio(uint16_t mask,uint16_t hop,uint8_t brightness);
  bool moodsEnabled();
  bool ledEnabled();
  bool loggingEnabled();                   // Persists selected page in NVS.
  void cycleBrightness();        // USB-powered CYD; saves preferred backlight level.
  uint8_t page();
  uint8_t brightnessPercent();
  FGPluginView render(const FGSnapshot& snapshot);
}
