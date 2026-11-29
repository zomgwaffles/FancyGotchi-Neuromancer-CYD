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
constexpr uint8_t PAGE_COUNT = 6;
constexpr uint8_t SETTINGS_COUNT = 3;
constexpr uint8_t BRIGHTNESS_COUNT = 3;
uint8_t activeHop = 0;
uint16_t selectedChannels = 0x07FF;
bool useMoods = true;
bool useLed = true;
bool useLogging = false;
bool useWeb = false;
bool settingsOpen = false;
uint8_t selected = 0;
bool keyboardRequested = false;
constexpr uint16_t HOP_LEVELS[] = {250,500,100,150,750}; // preserve existing saved indices
constexpr const char* HOP_NAMES[] = {"NOMINAL","DAEMON","OVERCLOCK","SURGE","BREACH"};
constexpr uint8_t HOP_COUNT = sizeof(HOP_LEVELS)/sizeof(HOP_LEVELS[0]);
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
    prefs.putUShort("channels",selectedChannels);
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
    const uint8_t savedPage=prefs.getUChar("page", 0);
    activePage = savedPage < PAGE_COUNT ? savedPage : 0;
    activeBrightness = prefs.getUChar("bright", 0) % BRIGHTNESS_COUNT;
    const uint8_t savedHop=prefs.getUChar("hop",0);
    activeHop=savedHop<HOP_COUNT?savedHop:0;
    if(savedHop!=activeHop){prefs.putUChar("hop",activeHop);Serial.println("[PLUGIN] legacy hop migrated to NOMINAL (250ms)");}
    selectedChannels=prefs.getUShort("channels",0x07FF)&0x07FF;
    if(!selectedChannels)selectedChannels=0x07FF;
    useMoods = true; // Case moods are permanent.
    useLed = prefs.getBool("led", true);
    useLogging = prefs.getBool("logging", false);
    useWeb = prefs.getBool("web", false);
    prefs.end();
  }
  FGCore::setChannelMask(selectedChannels);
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
// SYSTEM category pages: RADIO, CAPTURE, DISPLAY, WEB, DECK.
static uint8_t optionCount() {
  switch(activePage) {case 0:return 12;case 1:return 1;case 2:return 2;case 3:return 1;default:return 2;}
}
void settingsNext() {
  selected=(selected+1)%optionCount();
}
void closeSettings() {
  settingsOpen=false;selected=0;
  Serial.println("[SETTINGS] return to category");
}
bool settingsHold() {
  switch(activePage) {
    case 0:
      if(selected==0){nextHopInterval();}
      else {const uint16_t bit=(uint16_t)(1U<<(selected-1));const uint16_t next=(uint16_t)(selectedChannels^bit);
        if(next){selectedChannels=next;FGCore::setChannelMask(selectedChannels);}}
      break;
    case 1:
      useLogging=!useLogging;FGStorage::setEnabled(useLogging);
      break;
    case 2:
      if(selected==0){activeBrightness=(activeBrightness+1)%BRIGHTNESS_COUNT;setBrightness();}
      else useLed=!useLed;
      break;
    case 3:
      useWeb=!FGWeb::active();
      if(useWeb&&!FGWeb::start())useWeb=false;
      if(!useWeb)FGWeb::stop();
      break;
    case 4: keyboardRequested=true;break;
  }
  save();
  return false;
}
bool applySetting(uint8_t category,uint8_t option){
  if(category>4)return false;
  activePage=category;selected=option;
  if(option>=optionCount()){selected=0;return false;}
  settingsHold();selected=0;
  return true;
}
bool consumeKeyboardRequest() { bool requested=keyboardRequested; keyboardRequested=false; return requested; }
bool inSettings() { return settingsOpen; }
void openSettings() { settingsOpen = true; selected = 0; Serial.printf("[SETTINGS] category=%u options=%u\\n",(unsigned)activePage,(unsigned)optionCount()); }
uint8_t settingsSelection() { return selected; }
uint16_t channelsMask(){return selectedChannels;}
void toggleChannel(uint8_t channel){
  if(channel<1||channel>11)return;
  const uint16_t next=(uint16_t)(selectedChannels^(1U<<(channel-1)));
  if(!next)return;
  selectedChannels=next;
  FGCore::setChannelMask(selectedChannels);
  save();
}
void nextHopInterval(){
  // Cycle slowest to fastest while preserving existing NVS indices.
  constexpr uint8_t NEXT_HOP[HOP_COUNT] = {3,0,4,2,1};
  activeHop=NEXT_HOP[activeHop];
  FGCore::setHopInterval(HOP_LEVELS[activeHop]);
  save();
}
bool configureRadio(uint16_t mask,uint16_t hop,uint8_t brightness){
  if(!mask || (mask&~0x07FFU))return false;
  uint8_t h=0,b=0;
  while(h<HOP_COUNT && HOP_LEVELS[h]!=hop)++h;
  while(b<BRIGHTNESS_COUNT && (uint16_t)LEVELS[b]*100/255!=brightness)++b;
  if(h==HOP_COUNT || b==BRIGHTNESS_COUNT)return false;
  selectedChannels=mask;activeHop=h;activeBrightness=b;
  FGCore::setChannelMask(mask);FGCore::setHopInterval(hop);setBrightness();save();return true;
}
bool channelEnabled(uint8_t channel){return channel>=1&&channel<=11&&(selectedChannels&(1U<<(channel-1)));}
uint16_t hopMs() { return HOP_LEVELS[activeHop]; }
const char* hopMode() { return HOP_NAMES[activeHop]; }
bool moodsEnabled() { return useMoods; }
bool ledEnabled() { return useLed; }
bool loggingEnabled() { return useLogging; }
uint8_t page() { return activePage; }
uint8_t brightnessPercent() { return (uint16_t)LEVELS[activeBrightness] * 100 / 255; }
FGPluginView render(const FGSnapshot& s) {
  (void)s;
  FGPluginView view{};
  switch(activePage) {
    case 0:
      snprintf(view.title,sizeof(view.title),"RADIO");
      snprintf(view.line1,sizeof(view.line1),"MODE : %s",hopMode());
      snprintf(view.line2,sizeof(view.line2),"CHANNELS : %u/11",(unsigned)__builtin_popcount((unsigned)selectedChannels));
      snprintf(view.line3,sizeof(view.line3),"HOLD : CONFIGURE");
      break;
    case 1:
      snprintf(view.title,sizeof(view.title),"CAPTURE");
      snprintf(view.line1,sizeof(view.line1),"PCAP : %s",useLogging?"ON":"OFF");
      snprintf(view.line3,sizeof(view.line3),"HOLD : TOGGLE");
      break;
    case 2:
      snprintf(view.title,sizeof(view.title),"DISPLAY");
      snprintf(view.line1,sizeof(view.line1),"BRIGHT : %u%%",(unsigned)brightnessPercent());
      snprintf(view.line2,sizeof(view.line2),"LED : %s",useLed?"ON":"OFF");
      snprintf(view.line3,sizeof(view.line3),"HOLD : CONFIGURE");
      break;
    case 3:
      snprintf(view.title,sizeof(view.title),"WEB");
      snprintf(view.line1,sizeof(view.line1),"DASHBOARD : %s",FGWeb::active()?"ON":"OFF");
      snprintf(view.line2,sizeof(view.line2),"IP : %.22s",FGWeb::active()?FGWeb::address():"--");
      snprintf(view.line3,sizeof(view.line3),"HOLD : TOGGLE");
      break;
    case 5:{
      const auto fs=FGFiles::snapshot();
      snprintf(view.title,sizeof(view.title),"DATA");
      snprintf(view.line1,sizeof(view.line1),"SD : %s",fs.present?"READY":"CHECK");
      snprintf(view.line2,sizeof(view.line2),"CSV / PCAP FILES");
      snprintf(view.line3,sizeof(view.line3),"HOLD : OPEN");
      break;
    }
    default:
      snprintf(view.title,sizeof(view.title),"DECK");
      snprintf(view.line1,sizeof(view.line1),"NAME : %.22s",FGDeck::name());
      snprintf(view.line2,sizeof(view.line2),"USER : %.22s",FGDeck::operatorName());
      snprintf(view.line3,sizeof(view.line3),"HOLD : CONFIGURE");
      break;
  }
  return view;
}
} // namespace FGPlugins
