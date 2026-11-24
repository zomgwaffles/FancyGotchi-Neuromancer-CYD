#include "fg_plugins.h"
#include <Preferences.h>
#include <cstdio>
#include "fg_core.h"
#include "fg_storage.h"
#include "fg_web.h"
#include "fg_deck.h"
#include "fg_intrusion.h"

namespace {
constexpr uint8_t PIN_BL = 21;
constexpr uint8_t PAGE_COUNT = 7;
constexpr uint8_t SETTINGS_COUNT = 9;
constexpr uint8_t BRIGHTNESS_COUNT = 3;
uint8_t activeHop = 0;
bool useMoods = true;
bool useLed = true;
bool useLogging = false;
bool useWeb = false;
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
    useWeb = prefs.getBool("web", false);
    prefs.end();
  }
  FGCore::setHopInterval(HOP_LEVELS[activeHop]);
  FGStorage::begin(useLogging);
  // Web mode is opt-in each boot; do not auto-enable a radio AP after power cycling.
  useWeb = false;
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
void settingsNext() {
  // Nine entries 0..8 (8 = EXIT).
  selected = (uint8_t)((selected + 1) % SETTINGS_COUNT);
  Serial.printf("[SETTINGS] selected=%u/%u (exit=8)\n",
                (unsigned)selected, (unsigned)(SETTINGS_COUNT - 1));
}
void closeSettings() {
  if (!settingsOpen) return;
  settingsOpen = false;
  selected = 0;
  Serial.println("[SETTINGS] close (long hold or EXIT)");
}
bool settingsHold() {
  switch (selected) {
    case 0: activeBrightness = (activeBrightness + 1) % BRIGHTNESS_COUNT; setBrightness(); break;
    case 1: activeHop = (activeHop + 1) % 3; FGCore::setHopInterval(HOP_LEVELS[activeHop]); break;
    case 2: useMoods = !useMoods; break;
    case 3: useLed = !useLed; break;
    case 4: useLogging = !useLogging; FGStorage::setEnabled(useLogging); break;
    case 5: useWeb = !FGWeb::active();
            if (useWeb && !FGWeb::start()) useWeb = false;
            if (!useWeb) FGWeb::stop();
            break;
    case 6: FGIntrusion::setEnabled(!FGIntrusion::enabled()); break;
    case 7: {
      static const char* presets[]={"CASE", "NEUROMANCER", "NIGHT CITY", "CYD-01"};
      uint8_t next=0;
      for(uint8_t i=0;i<4;++i) if(strcmp(FGDeck::name(),presets[i])==0) {next=(i+1)%4;break;}
      FGDeck::setName(presets[next]); break;
    }
    case 8: closeSettings(); return true;
  }
  save(); Serial.printf("[SETTINGS] updated=%u\n", selected); return false;
}
bool inSettings() { return settingsOpen; }
void openSettings() { settingsOpen = true; selected = 0; Serial.println("[SETTINGS] open items=9 (0..8)"); }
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
      snprintf(view.title, sizeof(view.title), "RADIO");
      snprintf(view.line1, sizeof(view.line1), "STA : %u  CH : %02u",
               (unsigned)s.activeStations, (unsigned)s.channel);
      snprintf(view.line2, sizeof(view.line2), "PK : %lu", (unsigned long)s.frames);
      snprintf(view.line3, sizeof(view.line3), "TOP : %.18s",
               s.strongestSSID[0] ? s.strongestSSID : "(hidden)");
      break;
    case 1:
      snprintf(view.title, sizeof(view.title), "TRAFFIC");
      snprintf(view.line1, sizeof(view.line1), "DATA : %lu", (unsigned long)s.dataFrames);
      snprintf(view.line2, sizeof(view.line2), "BCN : %lu", (unsigned long)s.beacons);
      snprintf(view.line3, sizeof(view.line3), "UNIQUE STA : %u",
               (unsigned)s.uniqueStations);
      break;
    case 2:
      snprintf(view.title, sizeof(view.title), "SYSTEM");
      snprintf(view.line1, sizeof(view.line1), "UPTIME : %lus", (unsigned long)FGDeck::uptimeSeconds());
      if (FGDeck::temperatureAvailable())
        snprintf(view.line2, sizeof(view.line2), "CHIP : %.1f C", (double)FGDeck::temperatureC());
      else snprintf(view.line2, sizeof(view.line2), "CHIP : N/A");
      snprintf(view.line3, sizeof(view.line3), "HEAP : %luK DROP:%lu", (unsigned long)(ESP.getFreeHeap()/1024UL), (unsigned long)s.dropped);
      break;
    case 3: {
      const FGStorageStats st=FGStorage::snapshot();
      snprintf(view.title, sizeof(view.title), "CAPTURES");
      snprintf(view.line1, sizeof(view.line1), "EAPOL : %lu", (unsigned long)s.eapolObserved);
      snprintf(view.line2, sizeof(view.line2), "PCAP : %lu", (unsigned long)st.saved);
      snprintf(view.line3, sizeof(view.line3), "SD : %s  LOG : %s",
               st.present ? "OK" : "--", st.enabled ? "ON" : "OFF");
      break;
    }
    case 4:
      snprintf(view.title, sizeof(view.title), "WEB");
      snprintf(view.line1, sizeof(view.line1), "WEB : %s", FGWeb::active() ? "ON" : "OFF");
      snprintf(view.line2, sizeof(view.line2), "IP : %s", FGWeb::active() ? FGWeb::address() : "--");
      snprintf(view.line3, sizeof(view.line3), "HOLD : SETTINGS");
      break;
    case 5:
      snprintf(view.title, sizeof(view.title), "SETTINGS");
      snprintf(view.line1, sizeof(view.line1), "DECK : %.20s", FGDeck::name());
      snprintf(view.line2, sizeof(view.line2), "HOP : %ums", (unsigned)hopMs());
      snprintf(view.line3, sizeof(view.line3), "HOLD : OPEN");
      break;
    default:
      snprintf(view.title, sizeof(view.title), "SESSION");
      snprintf(view.line1, sizeof(view.line1), "AP : %u  STA : %u", (unsigned)s.uniqueAPs, (unsigned)s.uniqueStations);
      snprintf(view.line2, sizeof(view.line2), "FRAMES : %lu", (unsigned long)s.frames);
      snprintf(view.line3, sizeof(view.line3), "DROPS : %lu", (unsigned long)s.dropped);
      break;
  }
  return view;
}
} // namespace FGPlugins
