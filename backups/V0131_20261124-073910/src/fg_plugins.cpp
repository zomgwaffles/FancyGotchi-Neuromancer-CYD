#include "fg_plugins.h"
#include <Preferences.h>
#include <cstdio>
#include "fg_core.h"
#include "fg_storage.h"
#include "fg_web.h"
#include "fg_deck.h"
#include "fg_intrusion.h"
#include "fg_wardrive.h"
#include "fg_apdb.h"
#include "fg_handshake.h"
#include "fg_files.h"

namespace {
constexpr uint8_t PIN_BL = 21;
constexpr uint8_t PAGE_COUNT = 11;
constexpr uint8_t SETTINGS_COUNT = 10;
constexpr uint8_t BRIGHTNESS_COUNT = 3;
uint8_t activeHop = 0;
bool useMoods = true;
bool useLed = true;
bool useLogging = false;
bool useWeb = false;
bool settingsOpen = false;
uint8_t selected = 0;
bool keyboardRequested = false;
constexpr uint16_t HOP_LEVELS[] = {250,500,1000};
constexpr uint8_t LEVELS[BRIGHTNESS_COUNT] = {255, 175, 90};
Preferences prefs;
uint8_t activePage = 0;
uint8_t intelIndex = 0;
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
void nextIntelAP(){ intelIndex=(uint8_t)(intelIndex+1); Serial.printf("[INTEL] index=%u\n",(unsigned)intelIndex); }
void cycleBrightness() {
  activeBrightness = (activeBrightness + 1) % BRIGHTNESS_COUNT;
  setBrightness();
  save();
  Serial.printf("[PLUGIN] brightness=%u%%\n", brightnessPercent());
}
void settingsNext() {
  // Ten entries 0..9 (9 = EXIT).
  selected = (uint8_t)((selected + 1) % SETTINGS_COUNT);
  Serial.printf("[SETTINGS] selected=%u/%u (exit=9)\n",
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
    case 7: keyboardRequested = true; break; // DECK
    case 8: keyboardRequested = true; break; // OPERATOR
    case 9: closeSettings(); return true;
  }
  save(); Serial.printf("[SETTINGS] updated=%u\n", selected); return false;
}
bool consumeKeyboardRequest() { bool requested=keyboardRequested; keyboardRequested=false; return requested; }
bool inSettings() { return settingsOpen; }
void openSettings() { settingsOpen = true; selected = 0; Serial.println("[SETTINGS] open items=10 (0..9)"); }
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
      const auto hs=FGHandshake::status();
      snprintf(view.line2,sizeof(view.line2),"PCAP:%lu  4WAY:%lu",
               (unsigned long)st.saved,(unsigned long)hs.complete);
      snprintf(view.line3,sizeof(view.line3),"PART:%lu SD:%s LOG:%s",
               (unsigned long)hs.partial, st.present?"OK":"--", st.enabled?"ON":"OFF");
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
      snprintf(view.line1, sizeof(view.line1), "HOLD : OPEN SETTINGS");
      snprintf(view.line2, sizeof(view.line2), "HOP : %ums", (unsigned)hopMs());
      snprintf(view.line3, sizeof(view.line3), "TAP : NEXT PAGE");
      break;
    case 6: {
      const auto apdb=FGAPDB::status();
      snprintf(view.title, sizeof(view.title), "SESSION");
      snprintf(view.line1, sizeof(view.line1), "SD UNIQUE : %lu", (unsigned long)apdb.uniqueCommitted);
      snprintf(view.line2, sizeof(view.line2), "AP CACHE : %u", (unsigned)s.uniqueAPs);
      snprintf(view.line3, sizeof(view.line3), "SD ERR:%lu DROP:%lu",(unsigned long)apdb.ioErrors,(unsigned long)apdb.queueDrops);
      break;
    }
    case 7: {
      FGAccessPoint aps[16] = {};
      size_t count=FGCore::copyAccessPoints(aps,16,true);
      snprintf(view.title,sizeof(view.title),"NETWORK INTEL");
      if (!count) {
        snprintf(view.line1,sizeof(view.line1),"NO ACTIVE AP");
        snprintf(view.line2,sizeof(view.line2),"WAIT FOR BEACONS");
        snprintf(view.line3,sizeof(view.line3),"HOLD : NEXT AP");
      } else {
        const FGAccessPoint &ap=aps[intelIndex%count];
        snprintf(view.line1,sizeof(view.line1),"%.18s",ap.ssid[0]?ap.ssid:"(hidden)");
        snprintf(view.line2,sizeof(view.line2),"CH:%02u  RSSI:%d",(unsigned)ap.channel,(int)ap.rssi);
        snprintf(view.line3,sizeof(view.line3),"%02X:%02X:%02X:%02X:%02X:%02X",
          ap.bssid[0],ap.bssid[1],ap.bssid[2],ap.bssid[3],ap.bssid[4],ap.bssid[5]);
      }
      break;
    }
    case 8: {
      // AP distribution, NOT airtime occupancy or channel utilization.
      static FGAccessPoint aps[128];
      size_t count=FGCore::copyAccessPoints(aps,128,true);
      uint16_t ch[11]={};
      for(size_t i=0;i<count;i++) if(aps[i].channel>=1 && aps[i].channel<=11) ch[aps[i].channel-1]++;
      snprintf(view.title,sizeof(view.title),"CHANNEL APs");
      snprintf(view.line1,sizeof(view.line1),"CH01-04:%u %u %u %u",ch[0],ch[1],ch[2],ch[3]);
      snprintf(view.line2,sizeof(view.line2),"CH05-08:%u %u %u %u",ch[4],ch[5],ch[6],ch[7]);
      snprintf(view.line3,sizeof(view.line3),"09:%u 10:%u 11:%u",ch[8],ch[9],ch[10]);
      break;
    }
    case 9: {
      const FGWardrive::Status wd=FGWardrive::status();
      snprintf(view.title,sizeof(view.title),"WARDRIVE");
      snprintf(view.line1,sizeof(view.line1),"GPS : %s",wd.simulated?"SIMULATED":(wd.validFix?"FIX":"NO FIX"));
      if(wd.simulated || wd.validFix)
        snprintf(view.line2,sizeof(view.line2),"%.4f, %.4f",wd.latitude,wd.longitude);
      else snprintf(view.line2,sizeof(view.line2),"NO COORDINATES");
      snprintf(view.line3,sizeof(view.line3),wd.simulated?"HOLD : END SIM":(wd.logging?"HOLD : END LOG":(wd.validFix?"HOLD : START LOG":"HOLD : DESK SIM")));
      break;
    }
    case 10: {
      const auto fs=FGFiles::snapshot();
      snprintf(view.title,sizeof(view.title),"CAPTURE FILES");
      if (!fs.present) {
        snprintf(view.line1,sizeof(view.line1),"SD : NOT READY");
        snprintf(view.line2,sizeof(view.line2),"LOGS : UNAVAILABLE");
        snprintf(view.line3,sizeof(view.line3),"LONG HOLD : RETRY");
      } else if (!fs.count) {
        snprintf(view.line1,sizeof(view.line1),"NO PCAP/CSV FILES");
        snprintf(view.line2,sizeof(view.line2),"SD FREE:%llu MB",(unsigned long long)((fs.cardBytes>=fs.usedBytes?(fs.cardBytes-fs.usedBytes):0)/1048576ULL));
        snprintf(view.line3,sizeof(view.line3),"LONG HOLD : RESCAN");
      } else {
        FGFiles::Entry e{};
        if(FGFiles::selected(e)) {
          snprintf(view.line1,sizeof(view.line1),"%.22s",e.name);
          snprintf(view.line2,sizeof(view.line2),"SIZE : %lu KB",(unsigned long)((e.bytes+1023UL)/1024UL));
          snprintf(view.line3,sizeof(view.line3),"%u/%u FREE:%lluMB",(unsigned)(fs.selected+1),(unsigned)fs.count,(unsigned long long)((fs.cardBytes>=fs.usedBytes?(fs.cardBytes-fs.usedBytes):0)/1048576ULL));
        }
      }
      break;
    }
  }
  return view;
}
} // namespace FGPlugins
