#include "fg_plugins.h"
#include <Preferences.h>
#include <cstdio>
#include "fg_core.h"
#include "fg_storage.h"

namespace {
constexpr uint8_t PIN_BL = 21;
constexpr uint8_t PAGE_COUNT = 5;
constexpr uint8_t BRIGHTNESS_COUNT = 3;
uint8_t activeHop = 0;
bool useMoods = true;
bool useLed = true;
bool useLogging = false;
bool settingsOpen = false;
uint8_t selected = 0;
constexpr uint16_t HOP_LEVELS[] = {250,500,1000};
constexpr uint8_t LEVELS[BRIGHTNESS_COUNT] = {255, 175, 90};
Preferences prefs;
uint8_t activePage = 0;
uint8_t activeBrightness = 0;
void save() {
  if (prefs.begin("fg-neuro", false)) {
    prefs.putUChar("page", activePage);
    prefs.putUChar("bright", activeBrightness);
    prefs.putUChar("hop", activeHop);
    prefs.putBool("moods", useMoods);
    prefs.putBool("led", useLed);
    prefs.putBool("logging", useLogging);
    prefs.end();
  }
}
void setBrightness() {
  ledcWrite(PIN_BL, LEVELS[activeBrightness]);
}
}
namespace FGPlugins {
void begin() {
  if (prefs.begin("fg-neuro", false)) {
    activePage = prefs.getUChar("page", 0) % PAGE_COUNT;
    activeBrightness = prefs.getUChar("bright", 0) % BRIGHTNESS_COUNT;
    activeHop = prefs.getUChar("hop", 0) % 3;
    useMoods = prefs.getBool("moods", true);
    useLed = prefs.getBool("led", true);
    useLogging = prefs.getBool("logging", false);
    prefs.end();
  }
  FGCore::setHopInterval(HOP_LEVELS[activeHop]);
  FGStorage::begin(useLogging);
  pinMode(4, OUTPUT); pinMode(16, OUTPUT); pinMode(17, OUTPUT);
  digitalWrite(4, HIGH); digitalWrite(16, HIGH); digitalWrite(17, HIGH);
  if (ledcAttach(PIN_BL, 5000, 8)) setBrightness();
  else Serial.println("[PLUGIN] backlight PWM setup failed");
  Serial.printf("[PLUGIN] ready pages=%u page=%u brightness=%u%%\n",
                PAGE_COUNT, activePage, brightnessPercent());
}
void next() {
  activePage = (activePage + 1) % PAGE_COUNT;
  save();
  Serial.printf("[PLUGIN] page=%u\n", activePage);
}
void cycleBrightness() {
  activeBrightness = (activeBrightness + 1) % BRIGHTNESS_COUNT;
  setBrightness();
  save();
  Serial.printf("[PLUGIN] brightness=%u%%\n", brightnessPercent());
}
void settingsNext() { selected = (selected + 1) % 6; Serial.printf("[SETTINGS] selected=%u\n", selected); }
bool settingsHold() {
  switch (selected) {
    case 0: activeBrightness = (activeBrightness + 1) % BRIGHTNESS_COUNT; setBrightness(); break;
    case 1: activeHop = (activeHop + 1) % 3; FGCore::setHopInterval(HOP_LEVELS[activeHop]); break;
    case 2: useMoods = !useMoods; break;
    case 3: useLed = !useLed; break;
    case 4: useLogging = !useLogging; FGStorage::setEnabled(useLogging); break;
    case 5: settingsOpen = false; Serial.println("[SETTINGS] close"); return true;
  }
  save(); Serial.printf("[SETTINGS] updated=%u\n", selected); return false;
}
bool inSettings() { return settingsOpen; }
void openSettings() { settingsOpen = true; selected = 0; Serial.println("[SETTINGS] open"); }
uint8_t settingsSelection() { return selected; }
uint16_t hopMs() { return HOP_LEVELS[activeHop]; }
bool moodsEnabled() { return useMoods; }
bool ledEnabled() { return useLed; }
bool loggingEnabled() { return useLogging; }
uint8_t page() { return activePage; }
uint8_t brightnessPercent() { return (uint16_t)LEVELS[activeBrightness] * 100 / 255; }
FGPluginView render(const FGSnapshot& s) {
  FGPluginView view{};
  switch (activePage) {
    case 0:
      snprintf(view.title, sizeof(view.title), "PLUGIN // RADIO");
      snprintf(view.line1, sizeof(view.line1), "STA:%u CH:%02u PK:%lu", (unsigned)s.activeStations,
               (unsigned)s.channel, (unsigned long)s.frames);
      snprintf(view.line2, sizeof(view.line2), "TOP:%.21s", s.strongestSSID[0] ? s.strongestSSID : "(hidden)");
      break;
    case 1:
      snprintf(view.title, sizeof(view.title), "PLUGIN // TRAFFIC");
      snprintf(view.line1, sizeof(view.line1), "DATA:%lu BCN:%lu", (unsigned long)s.dataFrames, (unsigned long)s.beacons);
      snprintf(view.line2, sizeof(view.line2), "STA UNIQUE:%u", (unsigned)s.uniqueStations);
      break;
    case 2:
      snprintf(view.title, sizeof(view.title), "PLUGIN // SYSTEM");
      snprintf(view.line1, sizeof(view.line1), "UPTIME:%lus", (unsigned long)(millis()/1000UL));
      snprintf(view.line2, sizeof(view.line2), "HEAP:%luK", (unsigned long)(ESP.getFreeHeap()/1024UL));
      break;
    case 3: {
      const FGStorageStats st=FGStorage::snapshot();
      snprintf(view.title, sizeof(view.title), "PLUGIN // CAPTURES");
      snprintf(view.line1, sizeof(view.line1), "EAPOL:%lu SD:%s", (unsigned long)s.eapolObserved,
               st.present ? "OK" : "--");
      snprintf(view.line2, sizeof(view.line2), "PCAP:%lu LOG:%s", (unsigned long)st.saved,
               st.enabled ? "ON" : "OFF");
      break;
    }
    default:
      snprintf(view.title, sizeof(view.title), "PLUGIN // SETTINGS");
      snprintf(view.line1, sizeof(view.line1), "BRIGHT:%u%%", brightnessPercent());
      snprintf(view.line2, sizeof(view.line2), "HOLD: OPEN SETTINGS");
      break;
  }
  return view;
}
} // namespace FGPlugins
