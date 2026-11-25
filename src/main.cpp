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
// Standard ESP32-2432S028R CYD RGB LED: active-low red GPIO4, green GPIO16.
static constexpr uint8_t CYD_LED_RED = 4;
static constexpr uint8_t CYD_LED_GREEN = 16;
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
static constexpr int COMMS_Y = 35;
static constexpr int COMMS_W = 112;
static constexpr int COMMS_H = 165;
static constexpr int DATA_X = 130;
static constexpr int DATA_W = 180;

// Layout Lab export: neuromancer-layout(2).json, 320x240.
// Coordinates are authoritative; text values remain bound to live firmware data.
struct LayoutBox {int x,y,w,h; uint16_t color; uint8_t thickness;};
static constexpr LayoutBox L_OPERATOR={10,34,112,167,0x530D,1};
static constexpr LayoutBox L_RF={128,34,181,80,0x530D,1};
static constexpr LayoutBox L_MODS={128,121,181,80,0x530D,1};
static constexpr LayoutBox L_BUTTON={28,158,77,18,C_GREEN,1};
static constexpr LayoutBox L_PORTRAIT={30,65,73,89,0x530D,1};
static void drawLayoutBox(const LayoutBox &b,uint16_t color=0) {
  const uint16_t c=color?color:b.color;
  for(int i=0;i<b.thickness;++i)
    if(b.w>i*2 && b.h>i*2)tft.drawRect(b.x+i,b.y+i,b.w-2*i,b.h-2*i,c);
}
static void drawLayoutChrome(){
  tft.fillScreen(C_BG);
  tft.drawRect(3,3,314,234,C_FG);
  tft.drawFastHLine(4,27,312,C_MAGENTA);
  tft.drawFastHLine(4,210,312,C_DIM);
  drawLayoutBox(L_OPERATOR);drawLayoutBox(L_RF);drawLayoutBox(L_MODS);
  drawLayoutBox(L_PORTRAIT);
  tft.drawFastHLine(11,52,110,C_MAGENTA);
  tft.drawFastHLine(11,180,110,C_DIM);
  tft.drawFastHLine(129,53,179,C_MAGENTA);
  tft.drawFastHLine(129,141,179,C_MAGENTA);
}

static void drawFace(const NeuromancerArt &a, bool redInverse=false) {
  // Native 1:1 rendering; anchored near the upper left of the comms window.
  const int x0 = 30;
  const int y0 = 65;
  const uint32_t bits = (uint32_t)a.w * a.h;
  if(redInverse) tft.fillRect(x0,y0,a.w,a.h,C_RED);
  for (uint32_t y = 0; y < a.h; ++y) {
    int start = -1;
    for (uint32_t x = 0; x <= a.w; ++x) {
      const uint32_t pos = y * a.w + x;
      const bool on = (x < a.w && pos < bits)
          ? ((pgm_read_byte(a.data + (pos >> 3)) & (0x80 >> (pos & 7))) != 0)
          : false;
      if (on && start < 0) start = (int)x;
      if (!on && start >= 0) {
        tft.fillRect(x0 + start, y0 + (int)y, (int)x - start, 1, redInverse?C_BG:C_FG);
        start = -1;
      }
    }
  }
}

static size_t displayedFace = SIZE_MAX;
static bool displayedGrinInverse = false;
static int displayedNearby = INT32_MIN;
static int displayedStrongest = INT32_MIN;
static uint32_t displayedUnique = UINT32_MAX;
static uint32_t displayedNew = UINT32_MAX;
static uint32_t displayedCycles = UINT32_MAX;
static char displayedFooterTelemetry[80] = {};
static uint32_t lastFooterTelemetryPaint = 0;
// Footer element positions mirror the editable Layout Lab JSON defaults.
// Apply exported coordinates here when approving a revised layout.
static constexpr int FOOTER_MESSAGE_X=12, FOOTER_MESSAGE_Y=219;
static constexpr int FOOTER_CH_X=174, FOOTER_SD_X=211, FOOTER_MEM_RIGHT=307;
static constexpr int FOOTER_TELEMETRY_Y=219;
static constexpr int FOOTER_MESSAGE_MAX_PX=152;
static int displayedScanning = -1;
static int displayedGpsState = -1;
static int displayedWardriveState = -1;
static uint32_t displayedRunSecond = UINT32_MAX;
static uint32_t displayedRunAPs = UINT32_MAX;
static char displayedTransmission[48] = {};
static uint32_t displayedFrames = UINT32_MAX;
static uint32_t lastPluginPaint = 0;
static uint8_t displayedPage = 255;
static uint8_t gridPage = 0; // OVERVIEW, HANDSHAKES, SAT LINK, SCANNER, STORAGE
static uint8_t displayedGridPage = 255;
static uint32_t lastGridPaint = 0;
static char displayedLine1[32] = {};
static char displayedLine2[32] = {};
static char displayedLine3[32] = {};
static bool coreReady = false;
static bool wasSettings = false;
static uint32_t categoryOpenedAt=0;
static uint32_t lastCategoryPaint=0;
static uint8_t lastSettingsSelection = 255;
static uint8_t lastSettingsSignature = 255;
static bool lastWebActive = false;
static char lastSettingsName[21] = {};
static char lastSettingsOperator[21] = {};
static uint32_t handshakeLedUntil = 0;
static uint32_t previousHandshakeComplete = 0;
// Both real saved-capture events and the diagnostic use this same notification path.
static void notifyCompletedCapture(bool diagnostic, const char* ap) {
  if (FGPlugins::ledEnabled()) handshakeLedUntil = millis() + 500UL;
  if (diagnostic) {
    Serial.println("[DIAG] SIMULATED_4WAY_NOTIFICATION no PCAP, no counter increment");
    FGIntrusion::previewIce();
  } else {
    FGIntrusion::verifiedCapture(ap);
  }
}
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
  tft.fillRect(231,5,79,21,C_BG);
  tft.setTextColor(C_MAGENTA,C_BG);
  tft.drawRightString("UP-TIME",307,7,1);
  tft.setTextColor(C_GREEN,C_BG);
  tft.drawRightString(value,307,17,1);
}
static void renderFrame() {
  drawLayoutChrome();
  tft.setTextColor(C_FG,C_BG);
  char identity[48];
  snprintf(identity,sizeof(identity),"%s // %s",FGDeck::operatorName(),FGDeck::name());
  uint8_t titleFont=tft.textWidth(identity,2)<=215?2:1;
  while(strlen(identity)>3 && tft.textWidth(identity,titleFont)>215)
    identity[strlen(identity)-1]=0;
  tft.drawString(identity,10,titleFont==2?7:10,titleFont);
  drawUptime(true);
  tft.setTextColor(C_FG,C_BG);
  tft.drawString("UPLINK // ONLINE",18,40,1);
  tft.drawString("GRID //",137,36,2);
  displayedGridPage=255;
  tft.drawString("SYSTEM //",136,124,2);
}

static void drawWifiRow(int y,const char *value,uint16_t color=C_GREEN) {
  tft.fillRect(136,y,171,16,C_BG);
  tft.setTextColor(color,C_BG);
  tft.drawString(value,136,y,2);
}
static void drawPluginRow(int y,const char *value,uint16_t color) {
  tft.fillRect(136,y,171,16,C_BG);
  tft.setTextColor(color,C_BG);
  tft.drawString(value,136,y,2);
}

static void renderSettings() {
  const uint8_t category=FGPlugins::page();
  const uint8_t sel=FGPlugins::settingsSelection();
  // Draw static chrome once; repaint rows only when their values or selection change.
  static uint8_t previousCategory=255, previousSelection=255;
  static uint8_t previousWindow=255;
  static uint16_t previousMask=0xFFFF;
  static uint16_t previousHop=0xFFFF;
  static char previousRows[4][48]={{0}};
  const uint8_t windowStart=category==0 && sel>=4 ? (uint8_t)(sel-3) : 0;
  const bool initial=!wasSettings || previousCategory!=category || (category!=0 && previousWindow!=windowStart);
  if(initial){
    tft.fillScreen(C_BG);
    tft.drawRect(3,3,314,234,C_FG);
    tft.drawFastHLine(4,28,312,C_MAGENTA);
    tft.drawRect(281,5,29,21,C_MAGENTA);
    tft.setTextColor(C_WHITE,C_BG);
    tft.drawCentreString("X",295,8,2);
    previousSelection=255;
    for(auto &previousRow:previousRows)previousRow[0]=0;
  }
  static const char* names[]={"RADIO","CAPTURE","DISPLAY","WEB","DECK"};
  char heading[40];
  snprintf(heading,sizeof(heading),"SYSTEM // %s",names[category]);
  if(initial){tft.setTextColor(C_FG,C_BG);tft.drawString(heading,10,9,2);}
  if(category==0){
    // RADIO: direct touch channel grid. Cyan = enabled, dark blue = disabled.
    const uint16_t mask=FGPlugins::channelsMask();
    const uint16_t hop=FGPlugins::hopMs();
    if(initial || hop!=previousHop){
      tft.fillRect(13,35,294,30,C_BG);
      tft.drawRect(13,35,294,30,C_FG);
      char label[40];
      snprintf(label,sizeof(label),"MODE : %s (%ums)",FGPlugins::hopMode(),(unsigned)hop);
      tft.setTextColor(C_WHITE,C_BG);
      tft.drawCentreString(label,160,42,2);
    }
    for(uint8_t ch=1;ch<=11;++ch){
      const uint16_t bit=(uint16_t)(1U<<(ch-1));
      if(!initial && ((mask^previousMask)&bit)==0)continue;
      const int x=21+((ch-1)%4)*71;
      const int y=75+((ch-1)/4)*44;
      const bool enabled=(mask&bit)!=0;
      const uint16_t fill=enabled?C_FG:0x0863; // cyan / dark blue
      tft.fillRoundRect(x,y,62,36,5,fill);
      tft.drawRoundRect(x,y,62,36,5,enabled?C_WHITE:C_DIM);
      char label[5];snprintf(label,sizeof(label),"%u",(unsigned)ch);
      tft.setTextColor(enabled?C_BG:C_WHITE,fill);
      tft.drawCentreString(label,x+31,y+10,2);
    }
    if(initial){
      tft.setTextColor(C_DIM,C_BG);
      tft.drawString("TAP MODE / CHANNELS   X:CLOSE",12,218,1);
    }
    previousMask=mask;previousHop=hop;
    previousWindow=0;previousCategory=category;previousSelection=sel;
    wasSettings=true;
    return;
  }
  char row[48];
  const uint8_t count=category==0?4:category==3?1:category==1||category==4?2:3;
  for(uint8_t i=0;i<count;++i) {
    const int y=category==0?40+i*39:54+i*42;
    const uint8_t option=category==0?(uint8_t)(windowStart+i):i;
    row[0]=0;
    switch(category) {
      case 0:
        if(option==0)snprintf(row,sizeof(row),"MODE : %s",FGPlugins::hopMode());
        else snprintf(row,sizeof(row),"CHANNEL %02u : %s",(unsigned)option,FGPlugins::channelEnabled(option)?"ON":"OFF");
        break;
      case 1:
        if(i==0)snprintf(row,sizeof(row),"PCAP LOGGING : %s",FGPlugins::loggingEnabled()?"ON":"OFF");
        else snprintf(row,sizeof(row),"ICE NOTIFY : %s",FGIntrusion::enabled()?"ON":"OFF");
        break;
      case 2:
        if(i==0)snprintf(row,sizeof(row),"BRIGHTNESS : %u%%",(unsigned)FGPlugins::brightnessPercent());
        else if(i==1)snprintf(row,sizeof(row),"CASE MOODS : %s",FGPlugins::moodsEnabled()?"ON":"OFF");
        else snprintf(row,sizeof(row),"STATUS LED : %s",FGPlugins::ledEnabled()?"ON":"OFF");
        break;
      case 3: snprintf(row,sizeof(row),"WEB DASHBOARD : %s",FGWeb::active()?"ON":"OFF");break;
      default: snprintf(row,sizeof(row),"%s : %.22s",i==0?"DECK NAME":"OPERATOR",i==0?FGDeck::name():FGDeck::operatorName());break;
    }
    if(initial || strcmp(previousRows[i],row)!=0 || previousSelection!=sel){
      tft.fillRect(9,y-4,302,34,C_BG);
      if(option==sel)tft.drawRect(9,y-4,302,34,C_FG);
      tft.setTextColor(option==sel?C_GREEN:C_WHITE,C_BG);
      tft.drawString(row,19,y,2);
      snprintf(previousRows[i],sizeof(previousRows[i]),"%s",row);
    }
  }
  if(initial){
    tft.setTextColor(C_DIM,C_BG);
    tft.drawString("TAP:NEXT  HOLD:CHANGE  X:CLOSE",11,219,1);
  }
  previousWindow=windowStart;
  previousCategory=category;
  previousSelection=sel;
  wasSettings=true;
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
  // Red inverse blinks for the first 2s only; keep the grin steady for 0.5s, then smile.
  const bool grinActive = strcmp(NEURO_ART[currentFace].name,"grin")==0;
  const bool grinInverse = grinActive && FGBehavior::grinBlinkInverse();
  if (displayedFace != currentFace || displayedFaceVariant != wantsVariant || displayedGrinInverse != grinInverse) {
    // Case communicates mood through the original portrait alone.
    // Preserve the reserved lower COMMS area as clean negative space.
    // Clear the entire artwork footprint, not just the narrower layout frame.
    // The red inverse previously left pixels at the right/bottom edges.
    tft.fillRect(30,65,77,89,C_BG);
    drawFace(NEURO_ART[wantsVariant ? (size_t)faceByName("awake_2") : currentFace],grinInverse);
    displayedFace = currentFace;
    displayedFaceVariant = wantsVariant;
    displayedGrinInverse = grinInverse;
  }
  char buf[48];
  // Independent top GRID pages; refresh once per second, or immediately on tap.
  if(displayedGridPage!=gridPage || (uint32_t)(millis()-lastGridPaint)>=1000UL) {
    static const char* const names[]={"OVERVIEW","HANDSHAKES","SAT LINK","SCANNER","STORAGE"};
    const FGHandshake::Status hs=FGHandshake::status();
    const FGStorageStats sd=FGStorage::snapshot();
    const FGNmea::Fix gps=FGGps::snapshot();
    char a[40]={},b[40]={},c[40]={};
    switch(gridPage) {
      case 0:
        snprintf(a,sizeof(a),"AP : %d  TOTAL : %lu",nearby,(unsigned long)totalUnique);
        snprintf(b,sizeof(b),"NEW : %lu  RSSI : %d",(unsigned long)newLast,strongest);
        snprintf(c,sizeof(c),"CAP : %lu",(unsigned long)FGWardrive::status().observations);
        break;
      case 1:
        snprintf(a,sizeof(a),"EAPOL : %lu",(unsigned long)hs.eapolKey);
        snprintf(b,sizeof(b),"PARTIAL : %lu",(unsigned long)hs.partial);
        snprintf(c,sizeof(c),"4WAY : %lu",(unsigned long)hs.complete);
        break;
      case 2:
        snprintf(a,sizeof(a),"FIX : %s SAT : %u",FGGps::hasFreshFix()?"YES":"NO",(unsigned)gps.satellites);
        if(FGGps::hasFreshFix()){
          snprintf(b,sizeof(b),"LAT : %.6f",gps.latitude);
          snprintf(c,sizeof(c),"LON : %.6f",gps.longitude);
        }else{strcpy(b,"LAT : --");strcpy(c,"LON : --");}
        break;
      case 3:
        snprintf(a,sizeof(a),"CH : %02u STA : %u",(unsigned)state.channel,(unsigned)state.activeStations);
        snprintf(b,sizeof(b),"FRAMES : %lu",(unsigned long)state.frames);
        snprintf(c,sizeof(c),"DROP : %lu",(unsigned long)state.dropped);
        break;
      default:
        snprintf(a,sizeof(a),"SD : %s LOG : %s",sd.present?"OK":"--",sd.enabled?"ON":"OFF");
        snprintf(b,sizeof(b),"SAVED : %lu",(unsigned long)sd.saved);
        snprintf(c,sizeof(c),"ERRORS : %lu",(unsigned long)sd.errors);
        break;
    }
    tft.fillRect(190,35,96,17,C_BG); // title; preserve GPS icon at x288
    tft.setTextColor(C_FG,C_BG);
    tft.drawString(names[gridPage],191,gridPage==1?39:36,gridPage==1?1:2);
    drawWifiRow(57,a);
    drawWifiRow(76,b);
    drawWifiRow(95,c,C_AMBER);
    displayedGridPage=gridPage;lastGridPaint=millis();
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
    const int sx=288, sy=37;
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
    const uint16_t accent=wdState?C_AMBER:C_GREEN;
    tft.fillRect(L_BUTTON.x,L_BUTTON.y,L_BUTTON.w,L_BUTTON.h,C_BG);
    drawLayoutBox(L_BUTTON,accent);
    tft.setTextColor(accent,C_BG);
    tft.drawCentreString(wdState?"END RUN":"RUN THE GRID",67,163,1);
    displayedWardriveState = wdState;
  }
  const FGWardrive::Status run=FGWardrive::status();
  const uint32_t runSecond=run.elapsedMs/1000UL;
  if(displayedRunSecond!=runSecond || displayedRunAPs!=run.observations || displayedScanning!=(run.logging?1:0)){
    const uint32_t hh=runSecond/3600UL,mm=(runSecond/60UL)%60UL,ss=runSecond%60UL;
    char runLine[32];
    snprintf(runLine,sizeof(runLine),"%02lu:%02lu:%02lu",(unsigned long)hh,(unsigned long)mm,(unsigned long)ss);
    tft.fillRect(34,182,85,17,C_BG);
    tft.setTextColor(run.logging?C_AMBER:C_GREEN,C_BG);
    tft.drawString(runLine,39,182,2);
    displayedRunSecond=runSecond;displayedRunAPs=run.observations;
    displayedScanning=run.logging?1:0;
  }
  // Footer is a live event-queued message, not a Layout Lab sample literal.
  const char* transmission=FGBehavior::message();
  if(strcmp(displayedTransmission,transmission)!=0){
    tft.fillRect(FOOTER_MESSAGE_X,213,FOOTER_MESSAGE_MAX_PX,21,C_BG);
    tft.setTextColor(C_WHITE,C_BG);
    char clippedMessage[48];
    snprintf(clippedMessage,sizeof(clippedMessage),"%s",transmission);
    while(clippedMessage[0] && tft.textWidth(clippedMessage,1)>FOOTER_MESSAGE_MAX_PX)
      clippedMessage[strlen(clippedMessage)-1]=0;
    tft.drawString(clippedMessage,FOOTER_MESSAGE_X,FOOTER_MESSAGE_Y,1);
    snprintf(displayedTransmission,sizeof(displayedTransmission),"%s",transmission);
  }
  // Enlarged 180x98 plugin pane; only changed rows are redrawn.
  if (displayedPage != FGPlugins::page() ||
      (uint32_t)(millis() - lastPluginPaint) >= 1000) {
    FGPluginView view = FGPlugins::render(state);
    const bool newPage = displayedPage != FGPlugins::page();
    if (newPage) {
      tft.fillRect(136,123,171,17,C_BG);
      tft.setTextColor(C_FG, C_BG);
      // Equal-sized header labels. Short display aliases prevent overlap
      // within the 180px pane; the module's underlying name is unchanged.
      const char* moduleTitle=view.title;
      if(strcmp(moduleTitle,"NETWORK INTEL")==0) moduleTitle="INTEL";
      else if(strcmp(moduleTitle,"CAPTURE FILES")==0) moduleTitle="FILES";
      else if(strcmp(moduleTitle,"CHANNEL APs")==0) moduleTitle="SCANNER";
      tft.drawString("SYSTEM //",136,124,2);
      tft.drawString(moduleTitle,211,124,2);
    }
    if (newPage || strcmp(view.line1, displayedLine1) != 0) {
      drawPluginRow(145, view.line1, (FGPlugins::page()==3 || FGPlugins::page()==9)?C_WHITE:C_GREEN);
      strncpy(displayedLine1, view.line1, sizeof(displayedLine1) - 1);
      displayedLine1[sizeof(displayedLine1) - 1] = 0;
    }
    if (newPage || strcmp(view.line2, displayedLine2) != 0) {
      drawPluginRow(164, view.line2, (FGPlugins::page()==3 && FGHandshake::status().partial && !FGHandshake::status().complete)?C_AMBER:C_WHITE);
      strncpy(displayedLine2, view.line2, sizeof(displayedLine2) - 1);
      displayedLine2[sizeof(displayedLine2) - 1] = 0;
    }
    if (newPage || strcmp(view.line3, displayedLine3) != 0) {
      drawPluginRow(183, view.line3, (FGPlugins::page()==3 && FGHandshake::status().complete)?C_GREEN:((FGPlugins::page()==9)?C_WHITE:C_FG));
      strncpy(displayedLine3, view.line3, sizeof(displayedLine3) - 1);
      displayedLine3[sizeof(displayedLine3) - 1] = 0;
    }
    displayedPage = FGPlugins::page();
    lastPluginPaint = millis();
  }
  if(strcmp(displayedDeck,FGDeck::name())!=0 || strcmp(displayedOperator,FGDeck::operatorName())!=0){
    snprintf(displayedDeck,sizeof(displayedDeck),"%s",FGDeck::name());
    snprintf(displayedOperator,sizeof(displayedOperator),"%s",FGDeck::operatorName());
    // Repaint the chrome and invalidate cached content when identity changes.
    renderFrame();
    displayedFace=SIZE_MAX; displayedNearby=INT32_MIN; displayedUnique=UINT32_MAX;
    displayedNew=UINT32_MAX; displayedStrongest=INT32_MIN; displayedScanning=-1;
    displayedGpsState=-1; displayedWardriveState=-1;
    displayedRunSecond=UINT32_MAX; displayedRunAPs=UINT32_MAX;
    displayedTransmission[0]=0; displayedCycles=UINT32_MAX; displayedFooterTelemetry[0]=0; displayedPage=255;
    displayedLine1[0]=displayedLine2[0]=displayedLine3[0]=0;
    return;
  }
  // Three simultaneous, independently refreshed footer fields.
  // Keep the runner-message region independent; no rotating display.
  const FGStorageStats footerSD=FGStorage::snapshot();
  const auto footerDB=FGAPDB::status();
  const bool sdFault=footerSD.errors>0 || footerDB.ioErrors>0;
  char footer[64];
  snprintf(footer,sizeof(footer),"CH:%02u|SD:%s|MEM:%luK",
    (unsigned)state.channel,
    sdFault?"ERR":((footerSD.present || footerDB.mounted)?"OK":"--"),
    (unsigned long)(ESP.getFreeHeap()/1024UL));
  if(strcmp(displayedFooterTelemetry,footer)!=0) {
    tft.fillRect(FOOTER_CH_X,213,311-FOOTER_CH_X,21,C_BG);
    char value[24];
    tft.setTextColor(C_WHITE,C_BG);
    snprintf(value,sizeof(value),"CH:%02u",(unsigned)state.channel);
    tft.drawString(value,FOOTER_CH_X,FOOTER_TELEMETRY_Y,1);
    snprintf(value,sizeof(value),"SD:%s",sdFault?"ERR":((footerSD.present || footerDB.mounted)?"OK":"--"));
    tft.setTextColor(sdFault?C_AMBER:C_WHITE,C_BG);
    tft.drawString(value,FOOTER_SD_X,FOOTER_TELEMETRY_Y,1);
    snprintf(value,sizeof(value),"MEM:%luK",(unsigned long)(ESP.getFreeHeap()/1024UL));
    tft.setTextColor(C_WHITE,C_BG);
    tft.drawRightString(value,FOOTER_MEM_RIGHT,FOOTER_TELEMETRY_Y,1);
    snprintf(displayedFooterTelemetry,sizeof(displayedFooterTelemetry),"%s",footer);
  }
}

static uint32_t lastAPDBReport = 0;
static uint32_t lastLog = 0;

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
  // Only a completed, saved four-message handshake triggers the green LED.
  // No LED pulse for AP discoveries, channel hops, packets, or partial handshakes.
  const uint32_t completed = FGHandshake::status().complete;
  if (completed != previousHandshakeComplete) {
    previousHandshakeComplete = completed;
    // LED fires when the saved-completion event is consumed below, not from counters.
  }
  const bool captureFlash = FGPlugins::ledEnabled() &&
      handshakeLedUntil && (int32_t)(handshakeLedUntil - now) > 0;
  digitalWrite(CYD_LED_GREEN, captureFlash ? LOW : HIGH);
  // Red LED tracks the same inverse phase as the portrait; never remains latched on.
  digitalWrite(CYD_LED_RED,FGBehavior::grinBlinkInverse()?LOW:HIGH);
  FGBehavior::update(state, !FGIntrusion::active());
  if ((uint32_t)(now-lastFaceVariantAt)>=30000UL) {
    faceVariant=!faceVariant; lastFaceVariantAt=now;
  }
  const char* behaviorFace=FGBehavior::face();
  const char* mood = (FGPlugins::moodsEnabled() || strcmp(behaviorFace,"grin")==0) ? behaviorFace : "awake";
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
  digitalWrite(CYD_LED_RED,HIGH);
  pinMode(CYD_LED_RED,OUTPUT);
  digitalWrite(CYD_LED_GREEN,HIGH);
  pinMode(CYD_LED_GREEN,OUTPUT);
  tft.init();
  tft.setRotation(1);
  tft.invertDisplay(false); // ACCEPTED CYD ILI9341 hardware result
  currentFace = faceByName("awake");
  Serial.println("[NEUROMANCER] V0.11 GPS & wardrive + cyan header");
  // Boot terminal: real initialization stages plus cosmetic deck dialogue.
  FGDeck::begin();
  FGPlugins::begin();
  tft.fillScreen(C_BG);
  tft.drawRect(3,3,314,234,C_FG);
  tft.setTextColor(C_FG,C_BG);
  tft.drawCentreString("CYBERDECK // BOOT",160,16,2);
  // Cosmetic auto-login: no real password is read, stored or authenticated.
  auto blinkCursor=[&](int x,int y,uint8_t cycles) {
    for(uint8_t i=0;i<cycles;++i){
      tft.fillRect(x,y+2,7,13,C_FG); delay(230);
      tft.fillRect(x,y+2,7,13,C_BG); delay(230);
    }
  };
  auto typePrompt=[&](const char* prompt,const char* value,int y) {
    tft.setTextColor(C_FG,C_BG);
    tft.drawString(prompt,18,y,2);
    const int start=18+tft.textWidth(prompt,2);
    blinkCursor(start,y,2);
    char typed[21]={};
    for(size_t i=0;value[i] && i<sizeof(typed)-1;++i){
      typed[i]=value[i];typed[i+1]=0;
      tft.setTextColor(C_WHITE,C_BG);
      tft.drawString(typed,start,y,2);
      const int x=start+tft.textWidth(typed,2);
      tft.fillRect(x,y+2,7,13,C_FG);
      delay(100);
      tft.fillRect(x,y+2,7,13,C_BG);
    }
    blinkCursor(start+tft.textWidth(typed,2),y,1);
  };
  typePrompt("LOGIN: ",FGDeck::operatorName(),40);
  typePrompt("PASSWORD: ","******",62);
  blinkCursor(20,86,1);
  tft.drawRect(18,90,284,14,C_FG);
  constexpr uint8_t bootSteps=10;
  const char* history[5]={};
  uint8_t step=0;
  auto bootLine=[&](const char* line) {
    for(int i=0;i<4;++i)history[i]=history[i+1];
    history[4]=line;
    ++step;
    tft.fillRect(20,92,280*step/bootSteps,10,C_FG);
    tft.fillRect(15,116,290,85,C_BG);
    tft.setTextColor(C_FG,C_BG);
    for(int i=0;i<5;++i)if(history[i]){
      tft.drawString(">",18,118+i*16,1);
      tft.drawString(history[i],32,118+i*16,1);
    }
    delay(450);
  };
  bootLine("DECK PROFILE / MODS LOADED");
  FGTouch::begin();
  bootLine("TOUCH INTERFACE / INITIALIZED");
  coreReady = FGCore::begin();
  if (!coreReady) Serial.println("[NEUROMANCER] ERROR: passive core unavailable");
  bootLine(coreReady?"RF CORE / PASSIVE LINK ONLINE":"RF CORE / INIT FAILED");
  FGIntrusion::begin();
  FGBehavior::begin();
  bootLine("CASE / NEURAL INTERFACE LOADED");
  FGGps::begin();
  bootLine("SAT LINK / RECEIVER INIT");
  FGWardrive::begin();
  FGAPDB::begin();
  FGFiles::begin();
  FGUpload::begin();
  bootLine("GRID / STORAGE SERVICES INIT");
  bootLine("ALIGNING CHROME SYNAPSES...");
  bootLine("SYNCING CONSOLE COWBOY MATRIX...");
  bootLine("TUNING GHOST FREQUENCIES...");
  bootLine("JACKING INTO THE GRID...");
  tft.setTextColor(coreReady?C_FG:C_WHITE,C_BG);
  tft.drawCentreString(coreReady?"SYSTEM ONLINE":"SYSTEM / RF OFFLINE",160,216,2);
  delay(1500);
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
      notifyCompletedCapture(false,name);
    }
  }
  FGAPDB::tick();
  FGFiles::tick(false);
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
    if(action==FGTouch::Action::Tap){
      int16_t tx=0,ty=0;
      if(FGTouch::screenPoint(tx,ty) && tx>=277 && ty<=30)
        FGPlugins::closeSettings();
      else if(FGPlugins::page()==0 && FGTouch::screenPoint(tx,ty)){
        if(ty>=35 && ty<65 && tx>=13 && tx<307)FGPlugins::nextHopInterval();
        else if(ty>=75 && ty<199 && tx>=21 && tx<296){
          const int col=(tx-21)/71;
          const int row=(ty-75)/44;
          const int bx=21+col*71, by=75+row*44;
          const uint8_t ch=(uint8_t)(row*4+col+1);
          if(ch<=11 && tx<bx+62 && ty<by+36)FGPlugins::toggleChannel(ch);
        }
      }
      else FGPlugins::settingsNext();
    }
    else if(action==FGTouch::Action::Hold){
      int16_t tx=0,ty=0;
      if(FGTouch::screenPoint(tx,ty) && tx>=277 && ty<=30){
        FGPlugins::closeSettings();
      }else if(FGPlugins::page()!=0){
      const uint8_t category=FGPlugins::page();
      const uint8_t selected=FGPlugins::settingsSelection();
      FGPlugins::settingsHold();
      if(FGPlugins::consumeKeyboardRequest())FGKeyboard::open(category==4 && selected==1);
      }
    } // Exit only with the upper-right X; long holds do not change navigation.
  } else if(action==FGTouch::Action::Tap) {
    int16_t tx=0,ty=0;
    if(FGTouch::screenPoint(tx,ty)) {
      if(tx>=L_BUTTON.x&&tx<L_BUTTON.x+L_BUTTON.w&&ty>=L_BUTTON.y&&ty<L_BUTTON.y+L_BUTTON.h)
        FGWardrive::toggleRealSession();
      else if(tx>=L_RF.x&&tx<L_RF.x+L_RF.w&&ty>=L_RF.y&&ty<L_RF.y+L_RF.h){
        gridPage=(gridPage+1)%5;displayedGridPage=255;
      }else if(tx>=L_MODS.x&&tx<L_MODS.x+L_MODS.w&&ty>=L_MODS.y&&ty<L_MODS.y+L_MODS.h)
        FGPlugins::next();
    }
  } else if(action==FGTouch::Action::Hold) {
    int16_t tx=0,ty=0;
    if(FGTouch::screenPoint(tx,ty)&&tx>=L_MODS.x&&tx<L_MODS.x+L_MODS.w&&ty>=L_MODS.y&&ty<L_MODS.y+L_MODS.h)
      { if(FGPlugins::page()==3) { FGPlugins::settingsHold(); displayedPage=255; } else { FGPlugins::openSettings(); categoryOpenedAt=millis(); } }
  }
  if (!FGIntrusion::active()) renderChanged();
  delay(20);
}
