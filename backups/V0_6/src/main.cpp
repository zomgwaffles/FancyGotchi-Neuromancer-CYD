#include <Arduino.h>
#include <WiFi.h>
#include <TFT_eSPI.h>
#include "neuromancer_art.h"

// FancyGotchi Neuromancer Edition V0.6 - passive packet monitoring / modular terminal layout.
// CYD ILI9341_2, rotation 1, color inversion disabled (hardware confirmed).
TFT_eSPI tft;
static constexpr uint16_t C_BG = TFT_BLACK;
static constexpr uint16_t C_FG = TFT_CYAN;
static constexpr uint16_t C_WHITE = TFT_WHITE;
static constexpr uint16_t C_DIM = 0x4A69;
#include "fg_core.h"
#include "fg_touch.h"
#include "fg_plugins.h"
#include "fg_storage.h"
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
static int displayedOnline = -1;
static uint32_t displayedFrames = UINT32_MAX;
static uint32_t lastPluginPaint = 0;
static uint8_t displayedPage = 255;
static char displayedLine1[32] = {};
static char displayedLine2[32] = {};
static bool coreReady = false;
static bool wasSettings = false;
static uint8_t lastSettingsSelection = 255;
static uint8_t lastSettingsSignature = 255;
static uint32_t moodEventAt = 0;
static uint32_t discoveryAt = 0;

static void renderFrame() {
  tft.fillScreen(C_BG);  // Static chrome, drawn once.
  tft.drawRect(3, 3, 314, 234, C_FG);
  tft.drawFastHLine(4, 27, 312, C_FG);
  tft.drawFastHLine(4, 207, 312, C_FG);
  tft.setTextColor(C_FG, C_BG);
  tft.drawString("NEUROMANCER // CYD", 10, 9, 2);
  tft.setTextColor(C_DIM, C_BG);
  tft.drawRightString("V0.6", 309, 11, 1);

  // Left: framed radio/video comms feed.
  tft.drawRect(COMMS_X, COMMS_Y, COMMS_W, COMMS_H, C_FG);
  tft.drawFastHLine(COMMS_X + 1, COMMS_Y + 17, COMMS_W - 2, C_FG);
  tft.drawFastHLine(COMMS_X + 1, COMMS_Y + COMMS_H - 20, COMMS_W - 2, C_DIM);
  tft.setTextColor(C_FG, C_BG);
  tft.drawString("COMMS // 01", COMMS_X + 6, COMMS_Y + 4, 1);
  // Small terminal registration marks.
  tft.drawFastHLine(COMMS_X - 2, COMMS_Y - 4, 11, C_DIM);
  tft.drawFastVLine(COMMS_X - 4, COMMS_Y - 2, 11, C_DIM);
  tft.drawFastHLine(COMMS_X + COMMS_W - 9, COMMS_Y + COMMS_H + 3, 11, C_DIM);
  tft.drawFastVLine(COMMS_X + COMMS_W + 3, COMMS_Y + COMMS_H - 9, 11, C_DIM);

  // Right: two named, independent data regions.
  tft.drawRect(DATA_X, 35, DATA_W, 110, C_DIM);
  tft.drawFastHLine(DATA_X + 1, 52, DATA_W - 2, C_DIM);
  tft.setTextColor(C_FG, C_BG);
  tft.drawString("WIFI // PASSIVE", DATA_X + 8, 40, 1);
  tft.drawRect(DATA_X, 150, DATA_W, 50, C_DIM);
  tft.drawFastHLine(DATA_X + 1, 166, DATA_W - 2, C_DIM);
  // Plugin title and live rows are drawn by renderPlugin().
}

static void drawValue(int y, const char *value) {
  // Width confined to the Wi-Fi panel; clear one row, not the full screen.
  tft.fillRect(DATA_X + 8, y, DATA_W - 16, 18, C_BG);
  tft.setTextColor(C_WHITE, C_BG);
  tft.drawString(value, DATA_X + 9, y, 2);
}

static void renderSettings() {
  const uint8_t sel = FGPlugins::settingsSelection();
  const uint8_t signature = (uint8_t)(FGPlugins::brightnessPercent() ^ FGPlugins::hopMs() ^ (FGPlugins::moodsEnabled() ? 0x55 : 0) ^ (FGPlugins::ledEnabled() ? 0xA3 : 0) ^ (FGPlugins::loggingEnabled()?0xC7:0));
  if (wasSettings && lastSettingsSelection == sel && lastSettingsSignature == signature) return;
  // Full-screen clear only on deliberate settings input, never on radio refresh.
  tft.fillScreen(C_BG);
  tft.drawRect(3,3,314,234,C_FG);
  tft.drawFastHLine(4,28,312,C_FG);
  tft.setTextColor(C_FG,C_BG);
  tft.drawString("NEUROMANCER // SETTINGS",10,10,2);
  char row[42];
  for (uint8_t i=0; i<6; ++i) {
    const int y=37+i*29;
    if (sel==i) { tft.drawRect(9,y-3,302,27,C_FG); tft.setTextColor(C_FG,C_BG); }
    else tft.setTextColor(C_WHITE,C_BG);
    switch(i) {
      case 0: snprintf(row,sizeof(row),"DISPLAY  / BRIGHT %u%%",FGPlugins::brightnessPercent()); break;
      case 1: snprintf(row,sizeof(row),"RADIO    / HOP %ums",FGPlugins::hopMs()); break;
      case 2: snprintf(row,sizeof(row),"CHARACTER/ MOODS %s",FGPlugins::moodsEnabled()?"ON":"OFF"); break;
      case 3: snprintf(row,sizeof(row),"STATUS   / LED %s",FGPlugins::ledEnabled()?"ON":"OFF"); break;
      case 4: snprintf(row,sizeof(row),"STORAGE  / PCAP %s",FGPlugins::loggingEnabled()?"ON":"OFF"); break;
      default: snprintf(row,sizeof(row),"EXIT SETTINGS"); break;
    }
    tft.drawString(row,19,y,2);
  }
  tft.setTextColor(C_DIM,C_BG);
  tft.drawString("TAP: NEXT    HOLD: CHANGE / EXIT",11,216,1);
  wasSettings = true;
  lastSettingsSelection = sel;
  lastSettingsSignature = signature;
}

static void renderChanged() {
  if (FGPlugins::inSettings()) { renderSettings(); return; }
  if (wasSettings) {
    wasSettings = false;
    displayedFace = SIZE_MAX; displayedNearby = INT32_MIN;
    displayedStrongest = INT32_MIN; displayedUnique = UINT32_MAX;
    displayedNew = UINT32_MAX; displayedCycles = UINT32_MAX;
    displayedScanning = -1; displayedOnline = -1; displayedPage = 255;
    displayedLine1[0] = 0; displayedLine2[0] = 0;
    renderFrame();
  }
  if (displayedFace != currentFace) {
    // Clear only the artwork and mood label inside the comms window.
    tft.fillRect(COMMS_X + 2, COMMS_Y + 19, COMMS_W - 4, 96, C_BG);
    tft.fillRect(COMMS_X + 2, COMMS_Y + COMMS_H - 19, COMMS_W - 4, 17, C_BG);
    drawFace(NEURO_ART[currentFace]);
    tft.setTextColor(C_FG, C_BG);
    tft.drawCentreString(NEURO_ART[currentFace].name, COMMS_X + COMMS_W / 2,
                         COMMS_Y + COMMS_H - 16, 1);
    displayedFace = currentFace;
  }
  char buf[36];
  if (displayedNearby != nearby) {
    snprintf(buf, sizeof(buf), "APs: %d", nearby);
    drawValue(56, buf);
    displayedNearby = nearby;
  }
  if (displayedUnique != totalUnique) {
    snprintf(buf, sizeof(buf), "TOTAL AP: %lu", (unsigned long)totalUnique);
    drawValue(77, buf);
    displayedUnique = totalUnique;
  }
  if (displayedNew != newLast) {
    snprintf(buf, sizeof(buf), "NEW AP: %lu", (unsigned long)newLast);
    drawValue(98, buf);
    displayedNew = newLast;
  }
  if (displayedStrongest != strongest) {
    snprintf(buf, sizeof(buf), "RSSI: %d", strongest);
    drawValue(119, buf);
    displayedStrongest = strongest;
  }
  int scanning = scanInProgress ? 1 : 0;
  if (displayedScanning != scanning) {
    tft.fillRect(10, 187, 109, 14, C_BG);
    tft.setTextColor(C_FG, C_BG);
    tft.drawString(scanInProgress ? "MONITOR ACTIVE" : "MONITOR OFF", 13, 189, 1);
    displayedScanning = scanning;
  }
  int online = nearby > 0 ? 1 : 0;
  if (displayedOnline != online) {
    tft.fillRect(7, 211, 255, 22, C_BG);
    tft.setTextColor(C_WHITE, C_BG);
    tft.drawString(online ? "Case online. Jacking in..." : "Static. Nothing but static.", 12, 217, 1);
    displayedOnline = online;
  }
  // Constrain plugin repainting to its 180x50 pane; never clear chrome.
  if (displayedPage != FGPlugins::page() ||
      (uint32_t)(millis() - lastPluginPaint) >= 1000) {
    FGPluginView view = FGPlugins::render(state);
    const bool newPage = displayedPage != FGPlugins::page();
    if (newPage) {
      tft.fillRect(DATA_X + 2, 152, DATA_W - 4, 13, C_BG);
      tft.setTextColor(C_FG, C_BG);
      tft.drawString(view.title, DATA_X + 8, 155, 1);
    }
    if (newPage || strcmp(view.line1, displayedLine1) != 0 ||
        strcmp(view.line2, displayedLine2) != 0) {
      tft.fillRect(DATA_X + 2, 168, DATA_W - 4, 30, C_BG);
      tft.setTextColor(C_FG, C_BG);
      tft.drawString(view.line1, DATA_X + 7, 170, 1);
      tft.setTextColor(C_WHITE, C_BG);
      tft.drawString(view.line2, DATA_X + 7, 184, 1);
      strncpy(displayedLine1, view.line1, sizeof(displayedLine1));
      displayedLine1[sizeof(displayedLine1)-1] = 0;
      strncpy(displayedLine2, view.line2, sizeof(displayedLine2));
      displayedLine2[sizeof(displayedLine2)-1] = 0;
    }
    displayedPage = FGPlugins::page();
    lastPluginPaint = millis();
  }
  if (displayedCycles != cycles) {
    tft.fillRect(268, 211, 45, 22, C_BG);
    snprintf(buf, sizeof(buf), "H:%lu", (unsigned long)cycles);
    tft.setTextColor(C_WHITE, C_BG);
    tft.drawRightString(buf, 307, 217, 1);
    displayedCycles = cycles;
  }
}

static uint32_t lastLog = 0;
static uint32_t lastMoodCheck = 0;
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
  if (totalUnique > previousUnique) {
    discoveryAt = now;
    previousUnique = totalUnique;
    Serial.printf("[EVENT] AP_DISCOVERED total=%lu\n",(unsigned long)totalUnique);
    if (FGPlugins::ledEnabled()) { digitalWrite(16, LOW); moodEventAt = now; }
  }
  if (moodEventAt && (uint32_t)(now-moodEventAt)>100) { digitalWrite(16,HIGH); moodEventAt=0; }
  if (!FGPlugins::ledEnabled()) digitalWrite(16,HIGH);
  if ((uint32_t)(now - lastMoodCheck) >= 2000) {
    const char* mood = !FGPlugins::moodsEnabled() ? "awake" :
      ((uint32_t)(now - discoveryAt) < 3500 && totalUnique ? "happy" :
       (nearby > 50 ? "angry" : nearby ? "awake" : "sleep"));
    currentFace = faceByName(mood);
    lastMoodCheck = now;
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
  Serial.println("[NEUROMANCER] V0.6 capture + SD starting");
  FGPlugins::begin();
  FGTouch::begin();
  coreReady = FGCore::begin();
  if (!coreReady) Serial.println("[NEUROMANCER] ERROR: passive core unavailable");
  renderFrame();
  renderChanged();
}

void loop() {
  pollCore();
  FGStorage::tick();
  const FGTouch::Action action = FGTouch::tick();
  if (FGPlugins::inSettings()) {
    if (action == FGTouch::Action::Tap) FGPlugins::settingsNext();
    if (action == FGTouch::Action::Hold) FGPlugins::settingsHold();
  } else if (action == FGTouch::Action::Tap) {
    FGPlugins::next();
  } else if (action == FGTouch::Action::Hold) {
    if (FGPlugins::page() == 4) FGPlugins::openSettings();
    else FGPlugins::cycleBrightness();
  }
  renderChanged();
  delay(20);
}
