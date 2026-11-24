#include "fg_plugins.h"
#include <Preferences.h>
#include <cstdio>

namespace {
constexpr uint8_t PIN_BL = 21;
constexpr uint8_t PAGE_COUNT = 4;
constexpr uint8_t BRIGHTNESS_COUNT = 3;
constexpr uint8_t LEVELS[BRIGHTNESS_COUNT] = {255, 175, 90};
Preferences prefs;
uint8_t activePage = 0;
uint8_t activeBrightness = 0;
void setBrightness() {
  ledcWrite(PIN_BL, LEVELS[activeBrightness]);
}
}
namespace FGPlugins {
void begin() {
  if (prefs.begin("fg-neuro", false)) {
    activePage = prefs.getUChar("page", 0) % PAGE_COUNT;
    activeBrightness = prefs.getUChar("bright", 0) % BRIGHTNESS_COUNT;
    prefs.end();
  }
  if (ledcAttach(PIN_BL, 5000, 8)) setBrightness();
  else Serial.println("[PLUGIN] backlight PWM setup failed");
  Serial.printf("[PLUGIN] ready pages=%u page=%u brightness=%u%%\n",
                PAGE_COUNT, activePage, brightnessPercent());
}
void next() {
  activePage = (activePage + 1) % PAGE_COUNT;
  if (prefs.begin("fg-neuro", false)) {
    prefs.putUChar("page", activePage);
    prefs.end();
  }
  Serial.printf("[PLUGIN] page=%u\n", activePage);
}
void cycleBrightness() {
  activeBrightness = (activeBrightness + 1) % BRIGHTNESS_COUNT;
  setBrightness();
  if (prefs.begin("fg-neuro", false)) {
    prefs.putUChar("bright", activeBrightness);
    prefs.end();
  }
  Serial.printf("[PLUGIN] brightness=%u%%\n", brightnessPercent());
}
uint8_t page() { return activePage; }
uint8_t brightnessPercent() { return (uint16_t)LEVELS[activeBrightness] * 100 / 255; }
FGPluginView render(const FGSnapshot& s) {
  FGPluginView view{};
  switch (activePage) {
    case 0:
      snprintf(view.title, sizeof(view.title), "PLUGIN // RADIO");
      snprintf(view.line1, sizeof(view.line1), "STA:%u  CH:%02u  PKT:%lu", (unsigned)s.activeStations,
               (unsigned)s.channel, (unsigned long)s.frames);
      snprintf(view.line2, sizeof(view.line2), "DROP:%lu", (unsigned long)s.dropped);
      break;
    case 1:
      snprintf(view.title, sizeof(view.title), "PLUGIN // TRAFFIC");
      snprintf(view.line1, sizeof(view.line1), "BEACONS:%lu", (unsigned long)s.beacons);
      snprintf(view.line2, sizeof(view.line2), "STA UNIQUE:%u", (unsigned)s.uniqueStations);
      break;
    case 2:
      snprintf(view.title, sizeof(view.title), "PLUGIN // SYSTEM");
      snprintf(view.line1, sizeof(view.line1), "UPTIME:%lus", (unsigned long)(millis()/1000UL));
      snprintf(view.line2, sizeof(view.line2), "HEAP:%luK", (unsigned long)(ESP.getFreeHeap()/1024UL));
      break;
    default:
      snprintf(view.title, sizeof(view.title), "PLUGIN // SETTINGS");
      snprintf(view.line1, sizeof(view.line1), "BRIGHT:%u%%", brightnessPercent());
      snprintf(view.line2, sizeof(view.line2), "HOLD: DIM / TAP: NEXT");
      break;
  }
  return view;
}
} // namespace FGPlugins
