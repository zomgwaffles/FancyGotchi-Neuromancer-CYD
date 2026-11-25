#include <Arduino.h>
#include <WiFi.h>
#include <TFT_eSPI.h>
#include <esp_timer.h>
#include "neuromancer_art.h"

// FancyGotchi Neuromancer Edition V0.11 - GPS parser and real logging + event-driven behaviors.
// CYD ILI9341_2, rotation 1, color inversion disabled (hardware confirmed).
TFT_eSPI tft;
static constexpr uint16_t C_BG = 0x0000; // true black: accepted near-black theme
static constexpr uint16_t C_FG = 0x2DFF; // electric cyan
static constexpr uint16_t C_WHITE = 0xEFFF; // pearl text
static constexpr uint16_t C_MAGENTA = 0xE13F;
static constexpr uint16_t C_GREEN = 0x3FE2; // #39FF14 RGB565, approved brighter neon lime
static constexpr uint16_t C_AMBER = 0xFE20;
static constexpr uint16_t C_RED = 0xF9A6;
static constexpr uint16_t C_DIM = 0x31AB; // muted purple-gray outlines on black
#include "fg_core.h"
#include "fg_touch.h"
#include "fg_plugins.h"
#include "fg_storage.h"
#include "fg_web.h"
#include "fg_intrusion.h"
#include "fg_behavior.h"
#include "fg_deck.h"
#include "fg_keyboard.h"
#include "fg_wardrive.h"
#include "fg_gps.h"
#include "fg_apdb.h"
#include "fg_files.h"
#include "fg_upload.h"
// Wall-clock code remains in the project for future GPS use; HUD shows uptime.
#include "fg_handshake.h"
static FGSnapshot state;
static int nearby = 0;
static int strongest = -100;
static uint32_t totalUnique = 0;
static uint32_t newLast = 0;
static uint32_t cycles = 0;
static bool scanInProgress = false;
static size_t currentFace = 0;

static int faceByName(const char *name, int fallback=0) {
  for (size_t i=0; i<NEURO_ART_COUNT; ++i)
    if (strcmp(NEURO_ART[i].name, name) == 0) return (int)i;
  return fallback;
}

// Accepted V0.2.3 geometry: every portrait pixel maps to exactly one TFT pixel.
// Independent panes prevent redraws from erasing adjacent plugin content.
static constexpr int COMMS_X = 10;
static constexpr int COMMS_Y = 44;
static constexpr int COMMS_W = 112;
static constexpr int COMMS_H = 136;
static constexpr int DATA_X = 130;
static constexpr int DATA_W = 180;

static void drawFace(const NeuromancerArt &a) {
  // Native 1:1 rendering; anchored near the upper left of the comms window.
  const int x0 = COMMS_X + 9;
  const int y0 = COMMS_Y + 21;
  const uint32_t bits = (uint32_t)a.w * a.h;
  for (uint32_t y = 0; y < a.h; ++y) {
    int start = -1;
    for (uint32_t x = 0; x <= a.w; ++x) {
      const uint32_t pos = y * a.w + x;
      const bool on = (x < a.w && pos < bits)
          ? ((pgm_read_byte(a.data + (pos >> 3)) & (0x80 >> (pos & 7))) != 0)
          : false;
      if (on && start < 0) start = (int)x;
      if (!on && start >= 0) {
        tft.fillRect(x0 + start, y0 + (int)y, (int)x - start, 1, C_FG);
        start = -1;
      }
    }
  }
}

static size_t displayedFace = SIZE_MAX;
static int displayedNearby = INT32_MIN;
static int displayedStrongest = INT32_MIN;
static uint32_t displayedUnique = UINT32_MAX;
static uint32_t displayedNew = UINT32_MAX;
static uint32_t displayedCycles = UINT32_MAX;
static int displayedScanning = -1;
static int displayedGpsState = -1;
static int displayedWardriveState = -1;
static uint32_t displayedRunSecond = UINT32_MAX;
static uint32_t displayedRunAPs = UINT32_MAX;
static char displayedTransmission[48] = {};
static uint32_t displayedFrames = UINT32_MAX;
static uint32_t lastPluginPaint = 0;
static uint8_t displayedPage = 255;
static char displayedLine1[32] = {};
static char displayedLine2[32] = {};
static char displayedLine3[32] = {};
static bool coreReady = false;
static bool wasSettings = false;
static uint8_t lastSettingsSelection = 255;
static uint8_t lastSettingsSignature = 255;
static bool lastWebActive = false;
static char lastSettingsName[21] = {};
static char lastSettingsOperator[21] = {};
static uint32_t moodEventAt = 0;
static bool faceVariant = false;
static bool displayedFaceVariant = false;
static char displayedDeck[21] = {};
static char displayedOperator[21] = {};
static uint32_t lastFaceVariantAt = 0;

// The CYD has no battery-backed wall clock. Show monotonic running time instead.
// esp_timer_get_time() is 64-bit, avoiding the 49-day millis() wrap.
static uint64_t lastUptimeSecond=UINT64_MAX;
static void drawUptime(bool force=false) {
  const uint64_t seconds=(uint64_t)esp_timer_get_time()/1000000ULL;
  if(!force && lastUptimeSecond==seconds)return;
  lastUptimeSecond=seconds;
  const unsigned long long hours=(unsigned long long)(seconds/3600ULL);
  const unsigned minutes=(unsigned)((seconds/60ULL)%60ULL);
  const unsigned secs=(unsigned)(seconds%60ULL);
  char value[24];
  snprintf(value,sizeof(value),"%02llu:%02u:%02u",hours,minutes,secs);
  // Update only the top-right inset; don't erase the surrounding header.
  tft.fillRect(231,4,79,22,C_BG);
  tft.setTextColor(C_MAGENTA,C_BG);
  tft.drawRightString("UP-TIME",307,4,1);
  tft.setTextColor(C_GREEN,C_BG);
  tft.drawRightString(value,307,15,1);
}
static void renderFrame() {
  tft.fillScreen(C_BG);  // Static chrome, drawn once.
  tft.drawRect(3, 3, 314, 234, C_FG);
  tft.drawFastHLine(4, 27, 312, C_MAGENTA);
  tft.drawFastHLine(6, 30, 85, C_FG);
  tft.drawFastHLine(4, 207, 312, C_DIM);
  // Low-contrast corner chips: terminal chrome, no display-content shift.
  tft.fillRect(4,4,3,3,C_MAGENTA);
  tft.fillRect(313,233,3,3,C_MAGENTA);
  // Original bright cyan and larger font, LEFT-aligned. Reduce only if needed.
  char identity[48];
  snprintf(identity, sizeof(identity), "%s // %s", FGDeck::operatorName(), FGDeck::name());
  tft.setTextColor(C_FG, C_BG);
  const uint8_t titleFont=(tft.textWidth(identity,2)<=215)?2:1;
  if(tft.textWidth(identity,titleFont)>215) {
    // Preserve the operator prefix and separator as far as possible.
    while(strlen(identity)>3 && tft.textWidth(identity,titleFont)>215)
      identity[strlen(identity)-1]=0;
  }
  tft.drawString(identity,10,titleFont==2?6:10,titleFont);
  drawUptime(true);

  // Left: framed radio/video comms feed.
  tft.drawRect(COMMS_X, COMMS_Y, COMMS_W, COMMS_H, C_FG);
  tft.drawFastHLine(COMMS_X + 1, COMMS_Y + 17, COMMS_W - 2, C_MAGENTA);
  tft.drawFastHLine(COMMS_X + 1, COMMS_Y + COMMS_H - 20, COMMS_W - 2, C_DIM);
  tft.setTextColor(C_FG, C_BG);
  tft.drawString("OPERATOR // ONLINE", COMMS_X + 6, COMMS_Y + 4, 1);
  tft.fillRect(COMMS_X+COMMS_W-9,COMMS_Y+6,3,3,C_MAGENTA);
  // Small terminal registration marks.
  tft.drawFastHLine(COMMS_X - 2, COMMS_Y - 4, 11, C_DIM);
  tft.drawFastVLine(COMMS_X - 4, COMMS_Y - 2, 11, C_DIM);
  tft.drawFastHLine(COMMS_X + COMMS_W - 9, COMMS_Y + COMMS_H + 3, 11, C_DIM);
  tft.drawFastVLine(COMMS_X + COMMS_W + 3, COMMS_Y + COMMS_H - 9, 11, C_DIM);

  // Right: two named, independent data regions.
  // Compact Wi-Fi status (62px); larger plugin viewport (98px).
  tft.drawRect(DATA_X, 35, DATA_W, 62, C_DIM);
  tft.drawFastHLine(DATA_X + 1, 52, DATA_W - 2, C_MAGENTA);
  tft.setTextColor(C_FG, C_BG);
  tft.drawString("RF // SAT", DATA_X + 8, 40, 1);
  // GPS sprite owns this corner; no independent status dot.
  tft.drawRect(DATA_X, 102, DATA_W, 98, C_DIM);
  tft.drawFastHLine(DATA_X + 1, 125, DATA_W - 2, C_MAGENTA);
  // Plugin title and live rows are drawn by renderPlugin().
}

static void drawWifiRow(int y, const char *value) {
  // Compact 1x Wi-Fi telemetry; clear only the individual status row.
  tft.fillRect(DATA_X + 7, y, DATA_W - 14, 12, C_BG);
  tft.setTextColor(C_GREEN, C_BG);
  tft.drawString(value, DATA_X + 9, y + 1, 1);
}

static void drawPluginRow(int y, const char *value, uint16_t color) {
  // Prefer larger font 2; fall back to font 1 if data would be clipped.
  tft.fillRect(DATA_X + 5, y, DATA_W - 10, 20, C_BG);
  tft.setTextColor(color, C_BG);
  const uint8_t font = tft.textWidth(value, 2) <= DATA_W - 16 ? 2 : 1;
  tft.drawString(value, DATA_X + 8, y + (font == 1 ? 5 : 1), font);
}

static void renderSettings() {
  const uint8_t sel = FGPlugins::settingsSelection();
  const uint8_t signature = (uint8_t)(FGPlugins::brightnessPercent() ^ FGPlugins::hopMs() ^ (FGPlugins::moodsEnabled() ? 0x55 : 0) ^ (FGPlugins::ledEnabled() ? 0xA3 : 0) ^ (FGPlugins::loggingEnabled()?0xC7:0) ^ (FGIntrusion::enabled()?0x21:0));
  const bool webNow = FGWeb::active();
  if (wasSettings && lastSettingsSelection == sel && lastSettingsSignature == signature && lastWebActive == webNow && strcmp(lastSettingsName, FGDeck::name())==0 && strcmp(lastSettingsOperator,FGDeck::operatorName())==0) return;
  // Full-screen clear only on deliberate settings input, never on radio refresh.
  tft.fillScreen(C_BG);
  tft.drawRect(3,3,314,234,C_FG);
  tft.drawFastHLine(4,28,312,C_FG);
  tft.setTextColor(C_FG,C_BG);
  tft.drawString("NEUROMANCER // SETTINGS",10,10,2);
  char row[42];
  for (uint8_t i=0; i<10; ++i) {
    const int y=33+i*18;
    if (sel==i) { tft.drawRect(9,y-2,302,20,C_FG); tft.setTextColor(C_FG,C_BG); }
    else tft.setTextColor(C_WHITE,C_BG);
    switch(i) {
      case 0: snprintf(row,sizeof(row),"DISPLAY : BRIGHT %u%%",FGPlugins::brightnessPercent()); break;
      case 1: snprintf(row,sizeof(row),"RADIO : HOP %ums",FGPlugins::hopMs()); break;
      case 2: snprintf(row,sizeof(row),"CHARACTER : MOODS %s",FGPlugins::moodsEnabled()?"ON":"OFF"); break;
      case 3: snprintf(row,sizeof(row),"STATUS : LED %s",FGPlugins::ledEnabled()?"ON":"OFF"); break;
      case 4: snprintf(row,sizeof(row),"STORAGE : PCAP %s",FGPlugins::loggingEnabled()?"ON":"OFF"); break;
      case 5: snprintf(row,sizeof(row),"WEB : DASHBOARD %s",FGWeb::active()?"ON":"OFF"); break;
      case 6: snprintf(row,sizeof(row),"INTRUSIONS : %s",FGIntrusion::enabled()?"ON":"OFF"); break;
      case 7: snprintf(row,sizeof(row),"DECK NAME : %.20s",FGDeck::name()); break;
      case 8: snprintf(row,sizeof(row),"OPERATOR : %.16s",FGDeck::operatorName()); break;
      default: snprintf(row,sizeof(row),"EXIT SETTINGS"); break;
    }
    tft.drawString(row,19,y,2);
  }
  tft.setTextColor(C_DIM,C_BG);
  tft.drawString("TAP : NEXT  HOLD : SELECT  LONG HOLD : EXIT",11,218,1);
  // Explicit selected-item readout to prevent ambiguity with plugin-page IDs.
  char indexLabel[12];
  snprintf(indexLabel,sizeof(indexLabel),"%u / 9", (unsigned)sel);
  tft.drawRightString(indexLabel,307,11,1);
  wasSettings = true;
  lastSettingsSelection = sel;
  lastSettingsSignature = signature;
  lastWebActive = webNow;
  snprintf(lastSettingsName,sizeof(lastSettingsName),"%s",FGDeck::name());
  snprintf(lastSettingsOperator,sizeof(lastSettingsOperator),"%s",FGDeck::operatorName());
}

static void renderChanged() {
  if (FGKeyboard::active()) { FGKeyboard::draw(tft); return; }
  if (FGPlugins::inSettings()) { renderSettings(); return; }
  if (wasSettings) {
    wasSettings = false;
    displayedFace = SIZE_MAX; displayedNearby = INT32_MIN;
    displayedStrongest = INT32_MIN; displayedUnique = UINT32_MAX;
    displayedNew = UINT32_MAX; displayedCycles = UINT32_MAX;
    displayedScanning = -1; displayedTransmission[0] = 0;
    displayedPage = 255;
    displayedGpsState = -1; displayedWardriveState = -1;
    displayedRunSecond=UINT32_MAX; displayedRunAPs=UINT32_MAX;
    displayedLine1[0] = 0; displayedLine2[0] = 0; displayedLine3[0] = 0;
    renderFrame();
  }
  drawUptime();
  // Variants are source-accurate original portraits, when imported; swapping only
  // while Case is awake keeps the character from staring motionless for hours.
  const bool wantsVariant = NEURO_ART_COUNT && strcmp(NEURO_ART[currentFace].name,"awake")==0 && faceVariant && faceByName("awake_2",-1)>=0;
  if (displayedFace != currentFace || displayedFaceVariant != wantsVariant) {
    // Case communicates mood through the original portrait alone.
    // Preserve the reserved lower COMMS area as clean negative space.
    tft.fillRect(COMMS_X + 2, COMMS_Y + 19, COMMS_W - 4, 96, C_BG);
    drawFace(NEURO_ART[wantsVariant ? (size_t)faceByName("awake_2") : currentFace]);
    displayedFace = currentFace;
    displayedFaceVariant = wantsVariant;
  }
  char buf[48];
  if (displayedNearby != nearby || displayedUnique != totalUnique) {
    snprintf(buf, sizeof(buf), "AP : %d  TOTAL : %lu", nearby, (unsigned long)totalUnique);
    drawWifiRow(58, buf);
    displayedNearby = nearby;
    displayedUnique = totalUnique;
  }
  if (displayedNew != newLast || displayedStrongest != strongest) {
    snprintf(buf, sizeof(buf), "NEW : %lu  RSSI : %d", (unsigned long)newLast, strongest);
    drawWifiRow(75, buf);
    displayedNew = newLast;
    displayedStrongest = strongest;
  }
  // Home-screen GPS indicator, independent of the selected plugin.
  const int gpsState = FGGps::hasFreshFix() ? 2 : (FGGps::receiving() ? 1 : 0);
  if (displayedGpsState != gpsState) {
    // Diagonal 18x13 satellite bitmap: outlined solar arrays, central bus.
    // No disconnected dot; each pixel is explicitly authored.
    static const char* const sat[13] = {
      "..............#...",
      ".............###..",
      "............#..#..",
      "...........#..#...",
      "..........#..#....",
      ".........####.....",
      "........####......",
      ".......####.......",
      "......####........",
      ".....####.........",
      "....#..#..........",
      "...#..#...........",
      "....##............"
    };
    const int sx=289, sy=35;
    const uint16_t color=gpsState==2?C_GREEN:(gpsState==1?C_AMBER:C_RED);
    tft.fillRect(sx,sy,18,13,C_BG);
    for(int y=0;y<13;++y)
      for(int x=0;x<18;++x)
        if(sat[y][x]=='#')tft.drawPixel(sx+x,sy+y,color);
    displayedGpsState = gpsState;
  }
  // The portrait footer doubles as a touchable wardriving control.
  const int wdState = FGWardrive::status().logging ? 1 : 0;
  if (displayedWardriveState != wdState) {
    // Neon terminal command key, with cut corners and a bright live-state rail.
    // Preserve the original 98x15 touch target and COMMS frame boundaries.
    const int bx=COMMS_X+7, by=COMMS_Y+COMMS_H-18;
    const int bw=COMMS_W-14, bh=15;
    const uint16_t accent=wdState?C_AMBER:C_GREEN;
    tft.fillRect(COMMS_X+2,COMMS_Y+COMMS_H-19,COMMS_W-4,17,C_BG);
    tft.fillRect(bx+4,by,bw-8,bh,C_DIM);
    tft.fillRect(bx,by+4,bw,bh-8,C_DIM);
    tft.fillRect(bx+4,by+1,bw-8,bh-2,C_BG);
    tft.fillRect(bx+1,by+4,bw-2,bh-8,C_BG);
    tft.drawFastHLine(bx+5,by,bw-10,accent);
    tft.drawFastHLine(bx+5,by+bh-1,bw-10,accent);
    tft.drawFastVLine(bx,by+5,bh-10,accent);
    tft.drawFastVLine(bx+bw-1,by+5,bh-10,accent);
    tft.drawLine(bx+1,by+4,bx+4,by+1,accent);
    tft.drawLine(bx+bw-5,by+1,bx+bw-2,by+4,accent);
    tft.drawLine(bx+1,by+bh-5,bx+4,by+bh-2,accent);
    tft.drawLine(bx+bw-5,by+bh-2,bx+bw-2,by+bh-5,accent);
    tft.fillRect(bx+5,by+5,2,5,accent);
    tft.setTextColor(accent,C_BG);
    tft.drawCentreString(wdState?"END RUN":"RUN THE GRID",bx+bw/2+3,by+4,1);
    displayedWardriveState = wdState;
  }
  // Run telemetry belongs to START/STOP, not the always-on passive monitor.
  // CAP counts successfully written WiGLE AP rows, including repeated sightings.
  const FGWardrive::Status run=FGWardrive::status();
  const uint32_t runSecond=run.elapsedMs/1000UL;
  if(displayedRunSecond!=runSecond || displayedRunAPs!=run.observations || displayedScanning!=(run.logging?1:0)){
    tft.fillRect(10,184,112,21,C_BG);
    const uint32_t hh=runSecond/3600UL;
    const uint32_t mm=(runSecond/60UL)%60UL;
    const uint32_t ss=runSecond%60UL;
    char runLine[32];
    snprintf(runLine,sizeof(runLine),"RUN %02lu:%02lu:%02lu",(unsigned long)hh,(unsigned long)mm,(unsigned long)ss);
    tft.setTextColor(run.logging?C_GREEN:C_DIM,C_BG);
    tft.drawString(runLine,12,185,1);
    snprintf(runLine,sizeof(runLine),"CAP %lu%s",(unsigned long)run.observations,run.logging?" *":"");
    tft.setTextColor(run.logging?C_AMBER:C_WHITE,C_BG);
    tft.drawString(runLine,12,195,1);
    displayedRunSecond=runSecond;displayedRunAPs=run.observations;
    displayedScanning=run.logging?1:0;
  }
  // Event-queued Neuromancer locale: minimum 6s per line, three pending maximum.
  // Intrusion overlays suspend consumption but not passive scan sampling.
  const char* text = FGBehavior::message();
  if (strcmp(text, displayedTransmission) != 0) {
    tft.fillRect(7, 211, 255, 22, C_BG);
    tft.setTextColor(C_WHITE, C_BG);
    tft.drawString(text, 12, 217, 1);
    strncpy(displayedTransmission, text, sizeof(displayedTransmission)-1);
    displayedTransmission[sizeof(displayedTransmission)-1] = 0;
  }
  // Enlarged 180x98 plugin pane; only changed rows are redrawn.
  if (displayedPage != FGPlugins::page() ||
      (uint32_t)(millis() - lastPluginPaint) >= 1000) {
    FGPluginView view = FGPlugins::render(state);
    const bool newPage = displayedPage != FGPlugins::page();
    if (newPage) {
      tft.fillRect(DATA_X + 2, 104, DATA_W - 4, 20, C_BG);
      tft.setTextColor(C_FG, C_BG);
      // Equal-sized header labels. Short display aliases prevent overlap
      // within the 180px pane; the module's underlying name is unchanged.
      const char* moduleTitle=view.title;
      if(strcmp(moduleTitle,"NETWORK INTEL")==0) moduleTitle="INTEL";
      else if(strcmp(moduleTitle,"CAPTURE FILES")==0) moduleTitle="FILES";
      else if(strcmp(moduleTitle,"CHANNEL APs")==0) moduleTitle="CHANNEL";
      tft.drawString("SYS MODS", DATA_X + 7, 107, 2);
      tft.drawRightString(moduleTitle, DATA_X + DATA_W - 8, 107, 2);
    }
    if (newPage || strcmp(view.line1, displayedLine1) != 0) {
      drawPluginRow(129, view.line1, (FGPlugins::page()==3 || FGPlugins::page()==9)?C_WHITE:C_GREEN);
      strncpy(displayedLine1, view.line1, sizeof(displayedLine1) - 1);
      displayedLine1[sizeof(displayedLine1) - 1] = 0;
    }
    if (newPage || strcmp(view.line2, displayedLine2) != 0) {
      drawPluginRow(152, view.line2, (FGPlugins::page()==3 && FGHandshake::status().partial && !FGHandshake::status().complete)?C_AMBER:C_WHITE);
      strncpy(displayedLine2, view.line2, sizeof(displayedLine2) - 1);
      displayedLine2[sizeof(displayedLine2) - 1] = 0;
    }
    if (newPage || strcmp(view.line3, displayedLine3) != 0) {
      drawPluginRow(175, view.line3, (FGPlugins::page()==3 && FGHandshake::status().complete)?C_GREEN:((FGPlugins::page()==9)?C_WHITE:C_FG));
      strncpy(displayedLine3, view.line3, sizeof(displayedLine3) - 1);
      displayedLine3[sizeof(displayedLine3) - 1] = 0;
    }
    displayedPage = FGPlugins::page();
    lastPluginPaint = millis();
  }
  if (strcmp(displayedDeck,FGDeck::name())!=0 || strcmp(displayedOperator,FGDeck::operatorName())!=0) {
    snprintf(displayedDeck,sizeof(displayedDeck),"%s",FGDeck::name());
    snprintf(displayedOperator,sizeof(displayedOperator),"%s",FGDeck::operatorName());
    // Header includes the deck name, so update static chrome and invalidate rows.
    renderFrame();
    displayedFace=SIZE_MAX; displayedNearby=INT32_MIN; displayedUnique=UINT32_MAX;
    displayedNew=UINT32_MAX; displayedStrongest=INT32_MIN; displayedScanning=-1;
    displayedGpsState=-1; displayedWardriveState=-1;
    displayedRunSecond=UINT32_MAX; displayedRunAPs=UINT32_MAX;
    displayedTransmission[0]=0; displayedCycles=UINT32_MAX; displayedPage=255;
    displayedLine1[0]=displayedLine2[0]=displayedLine3[0]=0;
    return;
  }
  if (displayedCycles != cycles) {
    tft.fillRect(268, 211, 45, 22, C_BG);
    snprintf(buf, sizeof(buf), "H : %lu", (unsigned long)cycles);
    tft.setTextColor(C_WHITE, C_BG);
    tft.drawRightString(buf, 307, 217, 1);
    displayedCycles = cycles;
  }
}

static uint32_t lastAPDBReport = 0;
static uint32_t lastLog = 0;
static uint32_t previousUnique = 0;

static void pollCore() {
  FGCore::tick();
  state = FGCore::snapshot();
  nearby = state.activeAPs;
  strongest = state.strongestRSSI;
  totalUnique = state.uniqueAPs;
  newLast = state.newAPs;  // cumulative since boot, tracking capacity 128
  cycles = state.frames / 100; // coarse heartbeat for low-flicker footer
  scanInProgress = state.running;
  const uint32_t now = millis();
  if (state.discoveries > previousUnique) {
    previousUnique = state.discoveries;
    Serial.printf("[EVENT] AP_NEW_TO_CACHE total=%lu\n",(unsigned long)state.discoveries);
    if (FGPlugins::ledEnabled()) { digitalWrite(16, LOW); moodEventAt = now; }
  }
  if (moodEventAt && (uint32_t)(now-moodEventAt)>100) { digitalWrite(16,HIGH); moodEventAt=0; }
  if (!FGPlugins::ledEnabled()) digitalWrite(16,HIGH);
  FGBehavior::update(state, !FGIntrusion::active());
  if ((uint32_t)(now-lastFaceVariantAt)>=30000UL) {
    faceVariant=!faceVariant; lastFaceVariantAt=now;
  }
  const char* mood = FGPlugins::moodsEnabled() ? FGBehavior::face() : "awake";
  currentFace = faceByName(mood);
  if ((uint32_t)(now-lastAPDBReport)>=30000UL) {
    const auto db=FGAPDB::status();
    Serial.printf("[APDB] sd=%s committed=%lu discovery_events=%lu drops=%lu io_errors=%lu cache=%u\n",
      db.mounted?"OK":"--",(unsigned long)db.uniqueCommitted,
      (unsigned long)state.discoveries,(unsigned long)db.queueDrops,
      (unsigned long)db.ioErrors,(unsigned)state.uniqueAPs);
    // 'discoveries' is a lifetime discovery-event count, not the queue depth.
    lastAPDBReport=now;
  }
  if ((uint32_t)(now - lastLog) >= 10000) {
    Serial.printf("[CORE] AP=%u unique=%u station=%u frames=%lu drop=%lu ch=%u\n",
        (unsigned)state.activeAPs, (unsigned)state.uniqueAPs,
        (unsigned)state.activeStations, (unsigned long)state.frames,
        (unsigned long)state.dropped, (unsigned)state.channel);
    lastLog = now;
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(21, OUTPUT);
  digitalWrite(21, HIGH);
  tft.init();
  tft.setRotation(1);
  tft.invertDisplay(false); // ACCEPTED CYD ILI9341 hardware result
  currentFace = faceByName("awake");
  Serial.println("[NEUROMANCER] V0.11 GPS & wardrive + cyan header");
  FGDeck::begin();
  FGPlugins::begin();
  FGTouch::begin();
  coreReady = FGCore::begin();
  if (!coreReady) Serial.println("[NEUROMANCER] ERROR: passive core unavailable");
  FGIntrusion::begin();
  FGBehavior::begin();
  FGGps::begin();
  FGWardrive::begin();
  FGAPDB::begin();
  FGFiles::begin();
  FGUpload::begin();
  // One-time boot animation; after this, all paints use incremental redraw.
  tft.fillScreen(C_BG);
  tft.drawRect(3,3,314,234,C_FG);
  tft.setTextColor(C_FG,C_BG);
  tft.drawCentreString("CYBERDECK // BOOT",160,40,2);
  tft.setTextColor(C_WHITE,C_BG);
  tft.drawCentreString(FGDeck::operatorName(),160,76,2);
  tft.drawCentreString(FGDeck::name(),160,100,2);
  for(int frame=0;frame<8;frame++){
    tft.drawRect(31+frame*4,148,258-frame*8,31,C_DIM);
    tft.fillRect(41,158,frame*34,11,C_FG);
    delay(65);
  }
  tft.setTextColor(C_FG,C_BG);
  tft.drawCentreString("SYSTEM ONLINE",160,193,2);
  delay(250);
  renderFrame();
  renderChanged();
}

void loop() {
  pollCore();
  FGStorage::tick();
  // Only persisted, complete passive four-message exchanges can trigger ICE.
  if (!FGIntrusion::active()) {
    uint8_t bssid[6];
    if (FGHandshake::takeCompleted(bssid)) {
      char name[24];
      snprintf(name,sizeof(name),"%02X:%02X:%02X:%02X:%02X:%02X",
        bssid[0],bssid[1],bssid[2],bssid[3],bssid[4],bssid[5]);
      Serial.printf("[CAPTURE] COMPLETE_4WAY_SAVED AP=%s (not cryptographically authenticated)\n",name);
      FGIntrusion::verifiedCapture(name);
    }
  }
  FGAPDB::tick();
  FGFiles::tick(FGPlugins::page()==9 && !FGPlugins::inSettings() && !FGKeyboard::active());
  FGGps::tick();
  FGWardrive::tick(state);
  FGWeb::tick();
  const FGTouch::Action action = FGTouch::tick();
  if (FGIntrusion::tick(tft)) {
    if (FGIntrusion::takeoverComplete()) {
      // Repaint the original accepted chrome once and invalidate cached rows.
      renderFrame();
      displayedFace = SIZE_MAX; displayedNearby = INT32_MIN;
      displayedStrongest = INT32_MIN; displayedUnique = UINT32_MAX;
      displayedNew = UINT32_MAX; displayedCycles = UINT32_MAX;
      displayedScanning = -1; displayedTransmission[0] = 0;
      displayedGpsState=-1; displayedWardriveState=-1;
    displayedRunSecond=UINT32_MAX; displayedRunAPs=UINT32_MAX;
      displayedPage = 255; displayedLine1[0] = 0;
      displayedLine2[0] = 0; displayedLine3[0] = 0;
      if (FGPlugins::inSettings()) { wasSettings = false; lastSettingsSelection = 255; }
      if (FGKeyboard::active()) FGKeyboard::redraw();
    } else { delay(20); return; }
  }
  if (FGKeyboard::active()) {
    if ((action == FGTouch::Action::Tap && FGKeyboard::handleTap(tft)) ||
        (action == FGTouch::Action::LongHold && FGKeyboard::cancel())) {
      wasSettings=false;
      lastSettingsSelection=255;
      displayedDeck[0]=0;
    }
  } else if (FGPlugins::inSettings()) {
    if (action == FGTouch::Action::Tap) FGPlugins::settingsNext();
    if (action == FGTouch::Action::Hold) {
      FGPlugins::settingsHold();
      if(FGPlugins::consumeKeyboardRequest()) FGKeyboard::open(FGPlugins::settingsSelection()==8);
    }
    if (action == FGTouch::Action::LongHold) FGPlugins::closeSettings();
  } else if (action == FGTouch::Action::LongHold) {
    if (FGPlugins::page() == 9) FGFiles::refresh();
    else if (FGPlugins::page() == 3) FGIntrusion::previewIce();
    if (FGPlugins::page() == 2) FGIntrusion::preview();
  } else if (action == FGTouch::Action::Tap) {
    int16_t tx=0,ty=0;
    if (FGTouch::screenPoint(tx,ty) && tx>=COMMS_X+7 && tx<COMMS_X+COMMS_W-7 && ty>=COMMS_Y+COMMS_H-18 && ty<COMMS_Y+COMMS_H-3) {
      FGWardrive::toggleRealSession();
    } else FGPlugins::next();
  } else if (action == FGTouch::Action::Hold) {
    if (FGPlugins::page() == 9) FGFiles::next();
    else if (FGPlugins::page() == 7) FGPlugins::nextIntelAP();
    else if (FGPlugins::page() == 5 || FGPlugins::page() == 4) FGPlugins::openSettings();
    else if (FGPlugins::page() != 2 && FGPlugins::page() != 3) FGPlugins::cycleBrightness();
  }
  if (!FGIntrusion::active()) renderChanged();
  delay(20);
}
