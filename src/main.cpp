#include <Arduino.h>
#include <WiFi.h>
#include <TFT_eSPI.h>
#include <esp_timer.h>
#include <esp_system.h>
#include <esp_heap_caps.h>
#include <stdarg.h>
#include "fg_layout_generated.h"
#include "neuromancer_art.h"
#include "grid_case_art.h"
#include "grid_case_moods_generated.h"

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
static constexpr uint8_t CYD_LED_BLUE = 17;
static constexpr uint16_t C_DIM = 0x31AB; // muted purple-gray outlines on black
#include "fg_core.h"
#include "fg_dualcore.h"
#include "fg_array_records.h"
#include "fg_rfintel.h"
#include "fg_ghost_view.h"
#include "fg_ghost_labels.h"
#include "fg_ghost_session.h"
#include "fg_ghost_live.h"
#include "fg_touch.h"
#include "fg_plugins.h"
#include "fg_storage.h"
#include "fg_web.h"
#include "fg_intrusion.h"
#include "fg_behavior.h"
#include "fg_deck.h"
#include "fg_keyboard.h"
#include "fg_wardrive.h"
#include "fg_runintel.h"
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
#ifdef FG_UI_TEST
static const char* testFace=nullptr;
static const char* testMessage=nullptr;
static bool testGrinInverse=false;
#endif

// Extra mood IDs share the same goggles-down art set.
static constexpr const char* extraCaseNames[]={"grit","curious","excited"};
static const char* caseFaceName(size_t id){
  if(id<NEURO_ART_COUNT)return NEURO_ART[id].name;
  const size_t extra=id-NEURO_ART_COUNT;
  return extra<sizeof(extraCaseNames)/sizeof(*extraCaseNames)?extraCaseNames[extra]:"awake";
}
static int faceByName(const char *name, int fallback=0) {
  for (size_t i=0; i<NEURO_ART_COUNT; ++i)
    if (strcmp(NEURO_ART[i].name, name) == 0) return (int)i;
  for(size_t i=0;i<sizeof(extraCaseNames)/sizeof(*extraCaseNames);++i)
    if(!strcmp(extraCaseNames[i],name))return (int)(NEURO_ART_COUNT+i);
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
// Frame geometry is generated from the same JSON as Layout Lab.
static void drawLayoutBox(const LayoutBox &b,uint16_t color=0) {
  const uint16_t c=color?color:b.color;
  for(int i=0;i<b.thickness;++i)
    if(b.w>i*2 && b.h>i*2)tft.drawRect(b.x+i,b.y+i,b.w-2*i,b.h-2*i,c);
}
static void drawLayoutChrome(){
  tft.fillScreen(C_BG);
  tft.drawRect(3,3,314,25,C_FG);
  tft.drawFastHLine(4,LD_header_magenta,312,C_MAGENTA);
  tft.drawRect(3,LD_footer,314,240-LD_footer-3,C_FG);
  drawLayoutBox(L_OPERATOR);drawLayoutBox(L_RF);
  if(L_OPERATOR.w>2){
    tft.drawFastHLine(L_OPERATOR.x+1,LD_operator_magenta,L_OPERATOR.w-2,C_MAGENTA);
    tft.drawFastHLine(L_OPERATOR.x+1,LD_operator_magenta+18,L_OPERATOR.w-2,C_FG);
    tft.drawFastHLine(L_OPERATOR.x+4,LD_operator_bottom,L_OPERATOR.w-8,C_MAGENTA);
  }
  if(L_RF.w>2)tft.drawFastHLine(L_RF.x+1,LD_rf_magenta,L_RF.w-2,C_MAGENTA);
}

static void drawFace(const NeuromancerArt &a, bool redInverse=false) {
  // Native 1:1 rendering; anchored near the upper left of the comms window.
  const int x0 = L_PORTRAIT.x+(L_PORTRAIT.w-a.w)/2;
  const int y0 = L_PORTRAIT.y+(L_PORTRAIT.h-a.h)/2;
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
static int footerTelemetryLeft=310;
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
static uint8_t gridPage = 0; // RUN, OVERALL, HANDSHAKES, SAT LINK, SCANNER, STORAGE, SPECTRAL, DUAL CORE
static uint8_t displayedGridPage = 255;
static bool gridConfig=false;
static uint8_t configPage=0;
static int displayedC5State=-1;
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
static uint32_t uploadLedAt=0;
static bool uploadLedActive=false;
static uint32_t redTestUntil = 0;
static uint32_t blueLedUntil = 0;
static uint32_t iceBlinkAt=0;
static bool iceLedActive=false,iceLedShattered=false;
static uint32_t gpsWarningSeen=0,gpsWarningAt=0;
static uint8_t gpsWarningCode=0;
static bool gpsWarningDrawn=false;
static int gpsWarningPhase=-1;
static bool gpsWarningActive(){return gpsWarningCode && uint32_t(millis()-gpsWarningAt)<3000UL;}
static bool gpsRedPhase(uint32_t now){return gpsWarningCode && gpsWarningCode!=3 && uint32_t(now-gpsWarningAt)<1500UL && ((now-gpsWarningAt)/250UL)%2==0;}
static void updateBlueLED(uint32_t now){
  const bool ice=FGIntrusion::iceActive();
  if(ice && !iceLedActive){iceLedActive=true;iceLedShattered=false;}
  if(!ice && iceLedActive){
    iceLedActive=false;iceLedShattered=false;
    digitalWrite(CYD_LED_BLUE,HIGH);
  }
  if(ice){
    const bool lit=FGPlugins::ledEnabled() &&
      (!iceLedShattered || ((uint32_t)(now-iceBlinkAt)/80UL)%2==0);
    digitalWrite(CYD_LED_BLUE,lit?LOW:HIGH);
    return;
  }
  if(blueLedUntil && (!FGPlugins::ledEnabled() || (int32_t)(blueLedUntil-now)<=0)){
    digitalWrite(CYD_LED_BLUE,HIGH);blueLedUntil=0;
  }
}
static bool redOutputOn = false;
static void updateRedLED(uint32_t now){
  const bool diagnostic=redTestUntil && (int32_t)(redTestUntil-now)>0;
  // Red is unconfirmed hardware; retain only the explicit bench diagnostic.
  const bool fault=false,grin=false;
  const bool lit=FGPlugins::ledEnabled() && diagnostic;
  if(lit!=redOutputOn){
    pinMode(CYD_LED_RED,OUTPUT);
    Serial.printf("[LED] RED GPIO=%u %s diagnostic=%u fault=%u grin=%u\n",(unsigned)CYD_LED_RED,lit?"ON":"OFF",(unsigned)diagnostic,(unsigned)fault,(unsigned)grin);
    redOutputOn=lit;
  }
  digitalWrite(CYD_LED_RED,lit?LOW:HIGH);
}
static uint32_t previousHandshakeComplete = 0;
// Both real saved-capture events and the diagnostic use this same notification path.
static void notifyCompletedCapture(bool diagnostic, const char* ap) {
  if (diagnostic) {
    Serial.println("[DIAG] SIMULATED_4WAY_NOTIFICATION no PCAP, no counter increment");
    FGIntrusion::previewIce();
  } else {
    FGIntrusion::verifiedCapture(ap);
  }
}


static char displayedDeck[21] = {};
static char displayedOperator[21] = {};


// Individual text elements are compiled directly from the editable layout JSON.
struct LayoutPaintCache {
  // At native screen width no rendered font-1 label exceeds 63 characters.
  char value[64];
  int16_t x,y,w,h;
  bool drawn;
};
static LayoutPaintCache layoutPaint[LT_COUNT]={};
static void clearLayoutText(LayoutTextId id){
  auto& p=layoutPaint[id];
  if(p.drawn && p.w>0 && p.h>0)tft.fillRect(p.x,p.y,p.w,p.h,C_BG);
  p.drawn=false;p.value[0]=0;
}
static void resetLayoutText(){memset(layoutPaint,0,sizeof(layoutPaint));}
static void drawLayoutText(LayoutTextId id,const char* value=nullptr,int maxWidth=0){
  const auto& s=L_TEXT[id];auto& p=layoutPaint[id];
  if(s.hide){clearLayoutText(id);return;}
  if(!value)value=s.text;
  char text[129];snprintf(text,sizeof(text),"%s",value);
  const uint8_t font=s.size==2?2:1;
  const uint8_t scale=s.size<=2?1:s.size-1;
  tft.setTextSize(scale);
  int available=s.align==0?317-s.x:s.align==2?s.x-3:2*min(s.x-3,317-s.x);
  if(maxWidth>0 && maxWidth<available)available=maxWidth;
  if(available<=0){clearLayoutText(id);tft.setTextSize(1);return;}
  while(text[0] && tft.textWidth(text,font)>available)text[strlen(text)-1]=0;
  if(p.drawn && strcmp(p.value,text)==0){tft.setTextSize(1);return;}
  clearLayoutText(id);
  if(!text[0]){tft.setTextSize(1);return;}
  const int w=tft.textWidth(text,font),h=tft.fontHeight(font);
  const int x=s.x-(s.align==2?w:s.align==1?w/2:0);
  tft.setTextDatum(TL_DATUM);
  const bool sdError=(id==LT_footer_sd || id==LT_rf_storage_sd) && strstr(text,"ERR");
  tft.setTextColor(sdError?C_RED:s.color,C_BG);
  tft.drawString(text,x,s.y,font);
  p.x=x;p.y=s.y;p.w=w;p.h=h;p.drawn=true;
  snprintf(p.value,sizeof(p.value),"%s",text);
  tft.setTextSize(1);
}
static void drawLayoutFormat(LayoutTextId id,const char* format,...){
  char value[129];va_list args;va_start(args,format);
  vsnprintf(value,sizeof(value),format,args);va_end(args);
  drawLayoutText(id,value);
}
static void drawLayoutTime(LayoutTextId id,const char* prefix,uint64_t ms){
  const uint64_t sec=ms/1000ULL;
  drawLayoutFormat(id,"%s%02llu:%02u:%02u",prefix,(unsigned long long)(sec/3600ULL),
    (unsigned)((sec/60ULL)%60ULL),(unsigned)(sec%60ULL));
}

// The CYD has no battery-backed wall clock. Show monotonic running time.
static uint64_t lastUptimeSecond=UINT64_MAX;
static void drawUptime(bool force=false) {
  const uint64_t seconds=(uint64_t)esp_timer_get_time()/1000000ULL;
  if(!force && lastUptimeSecond==seconds)return;
  lastUptimeSecond=seconds;
  drawLayoutText(LT_header_uptime_label);
  drawLayoutTime(LT_header_uptime_value,"",seconds*1000ULL);
}
static void renderFrame() {
  drawLayoutChrome();
  resetLayoutText();
  displayedFooterTelemetry[0]=0;footerTelemetryLeft=L_TEXT[LT_footer_mem].x;
  displayedFace=SIZE_MAX;displayedWardriveState=-1;
  // Identity comes exclusively from the user's saved deck settings.
  // Fit both names into the space before the GPS/C5 indicators.
  char identity[48];
  snprintf(identity,sizeof(identity),"%s // %s",FGDeck::operatorName(),FGDeck::name());
  const auto& title=L_TEXT[LT_main_title];
  const int available=203-title.x;
  if(!title.hide){
    tft.setTextSize(1);tft.setTextDatum(TL_DATUM);
    tft.setTextColor(title.color,C_BG);
    if(tft.textWidth(identity,2)<=available){
      tft.drawString(identity,title.x,title.y,2);
    }else if(tft.textWidth(identity,1)<=available){
      tft.drawString(identity,title.x,title.y+4,1);
    }else{
      char first[24];
      snprintf(first,sizeof(first),"%s //",FGDeck::operatorName());
      tft.drawString(first,title.x,title.y,1);
      tft.drawString(FGDeck::name(),title.x,title.y+9,1);
    }
  }
  drawUptime(true);
  drawLayoutText(LT_operator_title,"UPLINK // ONLINE",L_OPERATOR.w-12);
  displayedGridPage=255;displayedGpsState=-1;displayedC5State=-1;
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
    static int previousC5=-1;
    const bool c5On=FGDualCore::autoEnabled();
    if(initial || previousC5!=(int)c5On){
      const uint16_t fill=c5On?C_FG:0x0863;
      tft.fillRoundRect(234,163,62,36,5,fill);
      tft.drawRoundRect(234,163,62,36,5,c5On?C_WHITE:C_DIM);
      tft.setTextColor(c5On?C_BG:C_WHITE,fill);
      tft.drawCentreString(c5On?"ARR ON":"ARR OFF",265,173,2);
      previousC5=c5On;
    }
    previousMask=mask;previousHop=hop;
    previousWindow=0;previousCategory=category;previousSelection=sel;
    wasSettings=true;
    return;
  }
  char row[48];
  const uint8_t count=category==0?4:category==3||category==1?1:2;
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
        snprintf(row,sizeof(row),"PCAP LOGGING : %s",FGPlugins::loggingEnabled()?"ON":"OFF");
        break;
      case 2:
        if(i==0)snprintf(row,sizeof(row),"BRIGHTNESS : %u%%",(unsigned)FGPlugins::brightnessPercent());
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

// Shared SD status for all HUD readouts; PCAP need not be enabled.
static const char* hudSDStatus(const FGStorageStats& capture,const FGAPDB::Status& db){
  if(capture.fault || capture.blocked || db.fault)return "ERR";
  return (capture.present || db.mounted)?"OK":"--";
}

// Unified GRID panel. Each row is independently cached; only changed rows
// are repainted. A complete panel clear happens only on view changes.
static constexpr uint8_t GRID_PAGES=8, CONFIG_PAGES=3;
static char panelRows[7][64]={};
static uint16_t panelColors[7]={};
static void panelRow(uint8_t row,const char* key,const char* val,uint16_t color=C_GREEN){
  if(row>=7)return;
  char combined[64];snprintf(combined,sizeof(combined),"%s|%s",key,val);
  if(!strcmp(panelRows[row],combined)&&panelColors[row]==color)return;
  snprintf(panelRows[row],sizeof(panelRows[row]),"%s",combined);panelColors[row]=color;
  const int y=59+row*16;
  tft.fillRect(124,y,188,15,C_BG);
  tft.drawFastHLine(126,y+14,185,0x032A);
  tft.setTextDatum(TL_DATUM);tft.setTextColor(C_FG,C_BG);
  tft.drawString(key,127,y+3,1);
  tft.setTextColor(color,C_BG);
  const int available=309-127-tft.textWidth(key,1)-7;
  char shortVal[48];snprintf(shortVal,sizeof(shortVal),"%s",val);
  const uint8_t font=1;
  while(shortVal[0]&&tft.textWidth(shortVal,font)>available)shortVal[strlen(shortVal)-1]=0;
  tft.drawRightString(shortVal,309,y+3,font);
}
static void panelNum(uint8_t row,const char* key,uint64_t value,uint16_t color=C_GREEN){
  char b[24];snprintf(b,sizeof(b),"%llu",(unsigned long long)value);panelRow(row,key,b,color);
}
static void panelTime(uint8_t row,const char* key,uint64_t ms){
  char b[32];uint64_t sec=ms/1000;snprintf(b,sizeof(b),"%02llu:%02u:%02u",(unsigned long long)(sec/3600),(unsigned)(sec/60%60),(unsigned)(sec%60));panelRow(row,key,b);
}
static void drawGridGear(){
  const uint16_t c=gridConfig?C_AMBER:C_FG;const int x=304,y=44;
  tft.drawCircle(x,y,6,c);tft.drawCircle(x,y,2,c);
  const int8_t d[][2]={{0,-1},{1,-1},{1,0},{1,1},{0,1},{-1,1},{-1,0},{-1,-1}};
  for(auto &v:d)tft.drawLine(x+v[0]*5,y+v[1]*5,x+v[0]*8,y+v[1]*8,c);
}
static void panelArrows(uint8_t page,uint8_t count){
  tft.drawFastHLine(124,183,188,C_MAGENTA);
  tft.drawLine(139,188,135,193,C_FG);tft.drawLine(135,193,139,198,C_FG);
  tft.drawLine(298,188,302,193,C_FG);tft.drawLine(302,193,298,198,C_FG);
  constexpr int pitch=13;
  const int first=218-(count-1)*pitch/2;
  for(uint8_t i=0;i<count;++i){
    tft.fillCircle(first+i*pitch,193,3,i==page?C_GREEN:0x032A);
  }
}
static void panelAction(uint8_t row,const char* key,const char* value,uint16_t c=C_FG){
  // 28px high touch targets for system actions.
  const int y=75+row*26;
  char b[64];snprintf(b,sizeof(b),"%s|%s",key,value);
  if(!strcmp(panelRows[row],b)&&panelColors[row]==c)return;
  snprintf(panelRows[row],sizeof(panelRows[row]),"%s",b);panelColors[row]=c;
  const int height=configPage==0?19:23;
  tft.fillRect(126,y,185,height,C_BG);tft.drawRect(126,y,185,height,C_FG);
  tft.setTextColor(C_FG,C_BG);tft.drawString(key,130,y+6,1);
  char v[45];snprintf(v,sizeof(v),"%s",value);
  const int limit=306-130-tft.textWidth(key,1)-5;
  const uint8_t font=1;
  while(v[0]&&tft.textWidth(v,font)>limit)v[strlen(v)-1]=0;
  tft.setTextColor(c==C_FG?C_GREEN:c,C_BG);tft.drawRightString(v,306,y+6,font);
}
// AP range label: array window state first (P5.2F), then the partial flag.
static const char* rfRangeLabel(){
  const auto s=FGRFIntel::status();
  switch(s.window){
    case GridProfile::Switching:return "AP RANGE (SWITCH)";
    case GridProfile::Acquiring:return "AP RANGE (ACQ)";
    case GridProfile::Stale:return "AP RANGE (STALE)";
    default:break;
  }
  return s.partial?"AP RANGE (PART)":"AP IN RANGE";
}
// Array worker rows (P5.2F): labels by role (0 idle, 1 2.4 GHz, 2 5 GHz, 3 BLE).
static const char* arrayProfileName(uint8_t p){
  static const char* n[]={"IDLE","GRID RUN","RF INTEL","NET INTEL","GHOST"};return p<5?n[p]:"?";
}
static void renderGridPanel(){
  const uint8_t key=gridConfig?100+configPage:gridPage;
  const bool full=displayedGridPage!=key;
  if(!full&&millis()-lastGridPaint<1000)return;
  displayedGridPage=key;lastGridPaint=millis();
  tft.setTextDatum(TL_DATUM);tft.setTextSize(1);
  const char* titles[]={"RUN DATA","OVERALL","HANDSHAKES","SAT LINK","SCANNER","STORAGE","SPECTRAL","ARRAY CONTROL"};
  if(full){
    tft.fillRect(120,34,196,170,C_BG);
    tft.drawFastHLine(124,56,188,C_MAGENTA);
    memset(panelRows,0,sizeof(panelRows));
    tft.setTextColor(C_MAGENTA,C_BG);tft.drawString("///",126,41,1);
    tft.setTextColor(C_FG,C_BG);tft.drawString(gridConfig?"SYS // CONFIG":titles[gridPage],150,37,2);
    drawGridGear();
    panelArrows(gridConfig?configPage:gridPage,gridConfig?CONFIG_PAGES:GRID_PAGES);
    if(gridConfig){tft.setTextColor(C_GREEN,C_BG);tft.drawString(configPage==0?"RADIO":configPage==1?"SYSTEM":"DECK",128,61,1);}
  }
  const auto run=FGWardrive::status();const auto db=FGAPDB::status();
  const auto sd=FGStorage::snapshot();const auto c5=FGDualCore::status();
  char b[48];
  if(gridConfig){
    if(configPage==0){
      snprintf(b,sizeof(b),"%s %u ms",FGPlugins::hopMode(),FGPlugins::hopMs());
      panelAction(0,"HOP",b);
      const uint16_t mask=FGPlugins::channelsMask();
      const uint16_t signature=mask|(FGDualCore::autoEnabled()?0x8000:0);
      static uint16_t previous=0xffff;
      if(full||previous!=signature){
        for(uint8_t i=0;i<12;++i){
          int x=126+(i%4)*46,y=98+(i/4)*25;
          bool on=i==11?FGDualCore::autoEnabled():((mask>>i)&1);
          const uint16_t fill=on?0x032A:0x0863;
          tft.fillRect(x,y,43,22,fill);tft.drawRect(x,y,43,22,on?C_FG:C_DIM);
          tft.setTextColor(on?(i==11?C_GREEN:C_FG):C_DIM,fill);
          if(i==11)snprintf(b,sizeof(b),"ARRAY");else snprintf(b,sizeof(b),"%u",i+1);
          tft.drawCentreString(b,x+21,y+3,2);
        }
        previous=signature;
      }
    }else if(configPage==1){
      panelAction(0,"PCAP",FGPlugins::loggingEnabled()?"ON":"OFF");
      snprintf(b,sizeof(b),"%u%%",FGPlugins::brightnessPercent());panelAction(1,"BRIGHT",b);
      panelAction(2,"LED",FGPlugins::ledEnabled()?"ON":"OFF");
      panelAction(3,"WEB",FGWeb::active()?"ON":"OFF",FGWeb::active()?C_GREEN:C_FG);
    }else{
      panelAction(0,"DECK",FGDeck::name());panelAction(1,"USER",FGDeck::operatorName());
      panelAction(2,"DATA VAULT","OPEN");
      panelAction(3,"WEB FILES",FGWeb::active()?"ONLINE":"START",FGWeb::active()?C_GREEN:C_FG);
    }
    return;
  }
  const auto intel=FGRunIntel::status();const auto hs=FGHandshake::status();const auto gps=FGGps::snapshot();
  switch(gridPage){
    case 0:
      panelNum(0,rfRangeLabel(),state.activeAPs);panelNum(1,"NEW",run.newAPs);
      panelNum(2,"TOTAL",intel.wifi);panelNum(3,"CAP",run.fourWayCaptures,C_AMBER);
      if(intel.bleReady)panelNum(4,intel.bleLimited?"BLE MIN":"BLE",intel.ble,0xB39F);else panelRow(4,"BLE","--",0xB39F);
      panelNum(5,"CSV ROWS",run.realObservations);
      snprintf(b,sizeof(b),"%s %u ms",FGPlugins::hopMode(),(unsigned)FGPlugins::hopMs());
      panelRow(6,"HOP",b);break;
    case 1:
      if(db.mounted||db.uniqueCommitted)panelNum(0,"WIFI",db.uniqueCommitted);else panelRow(0,"WIFI","--");
      panelNum(1,"RUNS",run.lifetimeRuns);panelNum(2,"CAP",run.lifetimeCAP,C_AMBER);
      if(intel.lifetimeKnown)panelNum(3,"BLE OWN",intel.lifetimeBLE,0xB39F);else panelRow(3,"BLE OWN","--",0xB39F);
      panelTime(4,"TOTAL TIME",run.lifetimeElapsedMs);panelRow(5,"SD",hudSDStatus(sd,db));break;
    case 2:
      panelNum(0,"EAPOL",hs.eapolKey);panelNum(1,"PARTIAL",hs.partial);
      panelNum(2,"4WAY",hs.complete,C_AMBER);panelNum(3,"SAVED",sd.saved);break;
    case 3:{
      const bool fix=FGGps::hasFreshFix();
      const bool uart=FGGps::receiving();
      const bool stale=gps.lastRmcMs && millis()-gps.lastRmcMs>=30000UL;
      const bool gsv=gps.lastGsvMs && millis()-gps.lastGsvMs<=15000UL;
      const char* lock=!uart?"OFFLINE":run.gpsFault?"STALE":run.suspended?"REACQUIRING":fix?"LOCKED":stale?"STALE":gps.lastRmcMs?"REACQUIRING":"ACQUIRING";
      panelRow(0,"FIX",lock,(!uart||run.gpsFault||(!fix&&stale))?C_RED:(fix&&!run.suspended)?C_GREEN:C_AMBER);
      if(gsv)snprintf(b,sizeof(b),"%u / %u",fix?gps.satellites:0,gps.satellitesInView);
      else snprintf(b,sizeof(b),"%u / --",fix?gps.satellites:0);
      panelRow(1,"SAT USED/VIEW",b);
      snprintf(b,sizeof(b),"%.6f",gps.latitude);panelRow(2,"LAT",fix?b:"--");
      snprintf(b,sizeof(b),"%.6f",gps.longitude);panelRow(3,"LON",fix?b:"--");
      snprintf(b,sizeof(b),"%.1f km/h",gps.speedKph);panelRow(4,"SPEED",fix?b:"--");
      if(gsv&&gps.strongestCn0)snprintf(b,sizeof(b),"%u dB-Hz",gps.strongestCn0);else snprintf(b,sizeof(b),"--");
      panelRow(5,"PEAK SIGNAL",b,gsv&&gps.strongestCn0>=30?C_GREEN:C_AMBER);
      panelRow(6,"UART",FGGps::receiving()?"ONLINE":"OFFLINE");break;}
    case 4:
      panelNum(0,"CHANNEL",state.channel);panelNum(1,"STATIONS",state.activeStations);
      panelNum(2,"FRAMES",state.frames);panelNum(3,"DROPS",state.dropped,C_AMBER);
      panelNum(4,"BEACONS",state.beacons);panelNum(5,"HOP MS",FGCore::hopInterval());
      panelRow(6,"RADIO",FGCore::hopPaused()?"PAUSED":"PASSIVE");break;
    case 5:
      panelRow(0,"SD",hudSDStatus(sd,db));panelRow(1,"LOG",sd.enabled?(run.gpsLoggingAllowed?"ON":"HOLD"):"OFF");
      panelNum(2,"SAVED",sd.saved);panelNum(3,"ERRORS",sd.errors,C_AMBER);panelNum(4,"DB RECORDS",db.recordsCommitted);
      panelNum(5,"DB ERRORS",db.ioErrors,C_AMBER);break;
    case 6:{
      const auto rf=FGCore::rfView();uint32_t rate[11]={},peak=1;
      for(unsigned i=0;i<11;++i){const auto& c=rf.channel[i];if(c.dwellMs)rate[i]=(uint64_t)c.frames*1000/c.dwellMs;peak=max(peak,rate[i]);}
      static uint8_t oldH[11]={};static uint16_t oldC[11]={};
      for(unsigned i=0;i<11;++i){
        uint8_t h=(uint64_t)rate[i]*79/peak;uint16_t color=rf.channel[i].disconnects>=20?C_RED:C_FG;
        int x=128+i*17;
        if(full||h!=oldH[i]||color!=oldC[i]){
          tft.fillRect(x,60,13,79-h,C_BG);if(h)tft.fillRect(x,139-h,13,h,color);
          oldH[i]=h;oldC[i]=color;
        }
        if(full){tft.setTextColor(C_WHITE,C_BG);tft.drawCentreString(String(i+1),x+6,142,1);}
      }
      panelRow(6,"ICE WATCH",rf.paused?"FROZEN":rf.elapsedMs?"SAMPLED":"WAITING",C_AMBER);break;}
    case 7:{
      using L=FGDualCore::LinkState;
      const uint16_t linkColor=c5.link==L::Fault?C_RED:c5.link==L::Linked?C_GREEN:(c5.link==L::Off||c5.link==L::Paused)?C_DIM:C_AMBER;
      const auto a=FGDualCore::arrayStatus();
      panelRow(0,"BRIDGE",a.verified?(a.guard?"BOOT GUARD":a.busy?"POLLING":"VERIFIED"):c5.reason,linkColor);
      if(a.verified){
        if(a.extra)snprintf(b,sizeof(b),"%u / %u +%u",a.assigned,a.workers,a.extra);else snprintf(b,sizeof(b),"%u / %u",a.assigned,a.workers);
        panelRow(1,"ASSIGNED",b,a.workers&&a.assigned==a.workers?C_GREEN:C_AMBER);
      }else panelRow(1,"ASSIGNED","--",C_DIM);
      // One row per worker (first 3 by id), labelled by its current role.
      const char* labels[]={"IDLE WKR","2.4G REC","5G REC","BLE REC"};
      for(unsigned i=0;i<3;++i){const auto& s=a.slots[i];const bool row=a.verified&&i<a.shown;
        if(row&&s.complete){snprintf(b,sizeof(b),"%u%s / %lus",s.records,s.truncated?"+":"",(unsigned long)(s.ageMs/1000));panelRow(i+2,labels[s.role&3],b,s.truncated?C_AMBER:s.role==3?0xB39F:C_GREEN);}
        else panelRow(i+2,row?labels[s.role&3]:"WORKER",!a.verified?"--":!row?"VACANT":s.role?"WAIT":"IDLE",C_DIM);
      }
      if(a.verified)panelNum(5,"POLL AGE (s)",a.ageMs/1000);else panelRow(5,"POLL AGE (s)","--");
      const auto win=(GridProfile::State)a.window;
      panelRow(6,"WINDOW",a.verified?GridCydRecords::stateName(win):"--",!a.verified?C_DIM:win==GridProfile::Live?C_GREEN:C_AMBER);break;}
  }
}

// Case animation: pose selection and tiny pixel-space motion only.
// The behavior engine remains the sole owner of mood and event timing.
enum class CaseMood:uint8_t { Awake, Happy, Grin, Angry, Sleep, Bored, Sad, Lonely, Left, Right, Broken, Upload, Ice, Grit, Curious, Excited };
struct CasePose {
  size_t art;
  int8_t nod=0,lean=0,tear=0,breath=0;
  uint8_t tearY=0,blink=0,mouth=0,expression=0,smoke=0;
  CaseMood mood=CaseMood::Awake;
  uint8_t effect=0,lens=0;
};
// RUN startup (legacy "grin") must show the illustrated clenched teeth
// through both normal and inverted flash phases, not the neutral bitmap.
static bool caseUsesGrit(CaseMood mood){
  return mood==CaseMood::Grin||mood==CaseMood::Grit;
}
static CasePose casePose(size_t mood,uint32_t age){
  CasePose p{};p.art=mood;
  const char* name=caseFaceName(mood);
  p.blink=(age%5100>=4800&&age%5100<4950)?1:0;
  if(!strcmp(name,"awake")||!strcmp(name,"awake_2")){
    const uint32_t t=age%6200;
    // The alternate smoking portrait is a separate mood, not a rapid cut.
    p.nod=(t>=1200&&t<2100)||(t>=4400&&t<5100)?1:0;
    p.breath=(t>=800&&t<2300)||(t>=3900&&t<5300)?1:0;
  }else if(!strcmp(name,"happy")){
    const uint32_t t=age%2200;p.nod=t>=120&&t<460?-1:0;
    p.breath=t>=140&&t<650?1:0;p.expression=1;p.mood=CaseMood::Happy;
  }else if(!strcmp(name,"grin")){
    // Preserve the original red inverse/LED cadence.
    p.nod=0;p.expression=1;p.mood=CaseMood::Grin;
  }else if(!strcmp(name,"look_l")||!strcmp(name,"look_r")){
    const bool left=!strcmp(name,"look_l");
    p.mood=left?CaseMood::Left:CaseMood::Right;
    p.lean=(age%2000)<1500?(left?-1:1):0;
  }else if(!strcmp(name,"sleep")){
    const uint32_t t=age%4000;
    p.nod=t>=1100&&t<2500?1:0;
    p.breath=t>=650&&t<3000?1:0;p.blink=2;p.expression=3;p.mood=CaseMood::Sleep;p.effect=(age/600)%4;
  }else if(!strcmp(name,"bored")){
    const uint32_t t=age%5300;p.nod=t>=1900&&t<2800?1:0;
    p.breath=t>=1500&&t<3100?1:0;p.expression=3;p.mood=CaseMood::Bored;
  }else if(!strcmp(name,"sad")){
    const uint32_t t=age%4300;p.nod=t>=700&&t<2500?1:0;
    p.breath=t>=1000&&t<2900?1:0;p.expression=3;p.mood=CaseMood::Sad;
  }else if(!strcmp(name,"lonely")){
    const uint32_t t=age%6100;p.lean=t>=1400&&t<2300?-1:t>=3800&&t<4600?1:0;
    p.mood=CaseMood::Lonely;p.effect=(age/750)%4;
  }else if(!strcmp(name,"angry")){
    const uint32_t t=age%2700;p.nod=t>=180&&t<430?-1:0;p.expression=2;p.mood=CaseMood::Angry;
  }else if(!strcmp(name,"grit")){
    p.mood=CaseMood::Grit;p.nod=(age%1800<300)?-1:0;
  }else if(!strcmp(name,"curious")){
    p.mood=CaseMood::Curious;p.lean=(age%2700<1800)?1:0;
    p.nod=(age%2700<1800)?-1:0;
  }else if(!strcmp(name,"excited")){
    p.mood=CaseMood::Excited;p.nod=(age%1600<350)?-1:0;
    p.breath=(age%1600<700)?1:0;
  }else if(!strcmp(name,"broken")){
    p.mood=CaseMood::Broken;p.effect=(age/140)%8;
    const uint32_t t=age%3900;
    if(t>=900&&t<1060){p.tear=2;p.tearY=19;}
    else if(t>=1240&&t<1380){p.tear=-1;p.tearY=28;}
  }else if(!strncmp(name,"upload",6)){
    p.mood=CaseMood::Upload;p.effect=(age/120)%16;
    p.tear=1;p.tearY=20+(age/180)%48;
  }else if(!strcmp(name,"ice")){
    p.mood=CaseMood::Ice;p.effect=(age/180)%12;
    const uint32_t t=age%2400;if(t>=1000&&t<1150){p.tear=1;p.tearY=24;}
  }
  return p;
}
// All moods wear the same goggles. The source face supplies the headset,
// hair, collar and lenses; only the lens interior and mouth are animated.
// Each mood has a genuine authored silhouette, with one unified goggles-down
// identity. The two approved portraits retain their original bitmap and offsets.
static const NeuromancerArt& caseMoodArt(const CasePose& p){
  switch(p.mood){
    case CaseMood::Awake:return !strcmp(caseFaceName(p.art),"awake_2")?CASE_MOOD_AWAKE_2:CASE_MOOD_AWAKE;
    case CaseMood::Happy:return CASE_MOOD_HAPPY;
    case CaseMood::Grin:case CaseMood::Grit:return CASE_MOOD_GRIT;
    case CaseMood::Angry:return CASE_MOOD_ANGRY;
    case CaseMood::Sleep:return CASE_MOOD_SLEEP;
    case CaseMood::Bored:return CASE_MOOD_BORED;
    case CaseMood::Sad:return CASE_MOOD_SAD;
    case CaseMood::Lonely:return CASE_MOOD_LONELY;
    case CaseMood::Left:return CASE_MOOD_LOOK_L;
    case CaseMood::Right:return CASE_MOOD_LOOK_R;
    case CaseMood::Broken:return CASE_MOOD_BROKEN;
    case CaseMood::Upload:return CASE_MOOD_UPLOAD;
    case CaseMood::Ice:return CASE_MOOD_ICE;
    case CaseMood::Curious:return CASE_MOOD_CURIOUS;
    case CaseMood::Excited:return CASE_MOOD_EXCITED;
  }
  return CASE_MOOD_AWAKE;
}
// Local lip regions measured independently on the new 103x96 portraits.
// Shift only the lower lip stroke for speech; never apply the old face mask
// to a different head angle or move the illustrated teeth during RUN flash.
// Keep prop metadata aligned with the selected authored portrait.
static CasePropSpec caseProp(const NeuromancerArt& a){
  if(&a==&CASE_MOOD_AWAKE)return CASE_PROP_AWAKE;
  if(&a==&CASE_MOOD_AWAKE_2)return CASE_PROP_AWAKE_2;
  if(&a==&CASE_MOOD_GRIT)return CASE_PROP_GRIT;
  if(&a==&CASE_MOOD_HAPPY)return CASE_PROP_HAPPY;
  if(&a==&CASE_MOOD_ANGRY)return CASE_PROP_ANGRY;
  if(&a==&CASE_MOOD_LOOK_L)return CASE_PROP_LOOK_L;
  if(&a==&CASE_MOOD_LOOK_R)return CASE_PROP_LOOK_R;
  if(&a==&CASE_MOOD_SLEEP)return CASE_PROP_SLEEP;
  if(&a==&CASE_MOOD_BORED)return CASE_PROP_BORED;
  if(&a==&CASE_MOOD_SAD)return CASE_PROP_SAD;
  if(&a==&CASE_MOOD_LONELY)return CASE_PROP_LONELY;
  if(&a==&CASE_MOOD_CURIOUS)return CASE_PROP_CURIOUS;
  if(&a==&CASE_MOOD_EXCITED)return CASE_PROP_EXCITED;
  if(&a==&CASE_MOOD_BROKEN)return CASE_PROP_BROKEN;
  if(&a==&CASE_MOOD_UPLOAD)return CASE_PROP_UPLOAD;
  return CASE_PROP_ICE;
}
// The prop is baked in; protect it from lip resampling or facial masks.
static bool casePropRegion(const CasePropSpec& c,int x,int y){
  if(!c.state)return false;
  const int loX=min((int)c.ax,(int)c.tx)-1,hiX=max((int)c.ax,(int)c.tx)+1;
  const int loY=min((int)c.ay,(int)c.ty)-1,hiY=max((int)c.ay,(int)c.ty)+2;
  return x>=loX&&x<=hiX&&y>=loY&&y<=hiY;
}
// Smoke starts at the fixed tip and always rises outward. No cigarette
// geometry is drawn here. Unlit and absent states emit nothing.
static bool caseSmokePixel(const CasePropSpec& c,int x,int y,uint8_t phase){
  if(c.state<2||c.state==3)return false;
  const int h=c.ty-y,dir=c.tx<c.ax?-1:1;
  // The baked tip remains present; only its outer ember flickers.
  if(h==0&&x==c.tx+dir&&phase!=0)return true;
  const int limit=c.state==2?13:17;
  if(h<1||h>limit)return false;
  static const int8_t calm[6]={0,1,1,0,-1,-1};
  static const int8_t rough[6]={0,2,-1,2,-2,0};
  const int offset=c.state==2?h/4+calm[(h/2+phase)%6]:h/3+rough[(h+phase)%6];
  if(c.state==5&&(h+phase)%4==0)return false;
  const int smokeX=c.tx+dir*offset;
  return x==smokeX||(c.state==4&&h<7&&x==smokeX+dir);
}
static bool caseNewLip(const CasePose& p,int x,int y){
  int x0=0,x1=0,y0=0,y1=0;
  switch(p.mood){
    case CaseMood::Awake:x0=41;x1=54;y0=50;y1=54;break;
    case CaseMood::Happy:x0=38;x1=57;y0=52;y1=56;break;
    case CaseMood::Angry:x0=40;x1=53;y0=61;y1=66;break;
    case CaseMood::Bored:x0=42;x1=54;y0=55;y1=60;break;
    case CaseMood::Sad:x0=41;x1=55;y0=62;y1=67;break;
    case CaseMood::Lonely:x0=35;x1=48;y0=37;y1=42;break;
    case CaseMood::Left:x0=27;x1=36;y0=51;y1=56;break;
    case CaseMood::Right:x0=68;x1=77;y0=50;y1=54;break;
    case CaseMood::Curious:x0=46;x1=58;y0=59;y1=64;break;
    case CaseMood::Excited:x0=38;x1=55;y0=54;y1=59;break;
    default:return false;
  }
  return x>=x0&&x<=x1&&y>=y0&&y<=y1;
}
static bool caseExpressionPixel(bool on,int x,int y,const CasePose& p){
  using M=CaseMood;
  const bool tension=caseUsesGrit(p.mood);
  // Stay inside the sloped visor interior, clear of its frame.
  // Both native poses use a sloped lens. Grit art is five pixels left
  // of the neutral portrait, so normalize its feature coordinates.
  const int gx=x+(tension?5:0);
  const bool lens=(gx>=28&&gx<=39&&y>=38-(gx-28)/3&&y<=42-(gx-28)/3)
    ||(gx>=43&&gx<=65&&y>=32-(gx-43)/7&&y<=35-(gx-43)/9);
  if(lens){
    if(p.mood==M::Sleep){if((gx+y)%3)on=false;}
    else{
      const int sweep=p.mood==M::Left?30+p.lens: p.mood==M::Right?49+p.lens:28+p.lens*2;
      if(gx==sweep||gx==sweep+1)on=true;
      if(p.mood==M::Excited&&((gx+2*y+p.lens)%7==0))on=true;
    }
  }
  // Mouth motions stay inside the cheek outline. The tension pose already
  // has illustrated teeth; do not overwrite them with the neutral mask.
  if(!tension&&x>=46&&x<=55&&y>=54&&y<=59){
    const int u=x-46;
    // Edit only lip strokes, not the whole patch of face shading.
    if(p.mood==M::Happy||p.mood==M::Grin){
      const int lip=56+(u>=2&&u<=7);
      if(y==lip)on=false;
      if(p.mood==M::Grin&&y==lip-1&&u>=2&&u<=7)on=true;
    }else if(p.mood==M::Sad||p.mood==M::Lonely){
      if(y==56-(u>=2&&u<=7))on=false;
    }else if(p.mood==M::Sleep||p.mood==M::Bored){
      if(y==56&&u>=2&&u<=7)on=false;
    }
    if(p.mouth&&y==58&&u>=3&&u<=7)on=false;
  }
  if(tension&&p.mood!=M::Grin&&p.mouth&&gx>=46&&gx<=55&&y==58)on=false;
  return on;
}
static bool caseEffectPixel(bool on,int x,int y,const CasePose& p){
  using M=CaseMood;
  // Small monochrome status motifs in clear upper/side margins.
  if(p.mood==M::Sleep && p.effect){
    const int xx=89,yy=4+(3-p.effect)*4;
    const int u=x-xx,v=y-yy;
    if(u>=0&&u<5&&v>=0&&v<5&&(v==0||v==4||u==4-v))on=true;
  }
  if(p.mood==M::Upload&&y==10+p.effect*4&&x>=3&&x<=99&&x%3==0)on=true;
  if(p.mood==M::Broken&&p.effect==3&&y>=35&&y<=36&&x>=12&&x<90)on=(x%7<2);
  if(p.mood==M::Ice&&p.effect<4&&x>=87&&x<=97&&y>=5&&y<=15){
    const int dx=x-92,dy=y-10;
    if(dx==0||dy==0||dx==dy||dx==-dy)on=true;
  }
  return on;
}
static void renderCase(bool inverse,const char* dialogue){
  constexpr int w=103,h=96,rowBytes=(w+7)/8;
  static uint8_t previous[h][rowBytes]={};
  static size_t mood=SIZE_MAX;
  static uint32_t moodAt=0;
  static CasePose last{};
  static bool valid=false;
  const uint32_t now=millis();
  if(mood!=currentFace){mood=currentFace;moodAt=now;}
  CasePose p=casePose(mood,now-moodAt);
  const uint32_t smokeInterval=p.mood==CaseMood::Angry?180:p.mood==CaseMood::Broken?140:p.mood==CaseMood::Excited?250:420;
  p.smoke=((now-moodAt)/smokeInterval)%4;
  const auto run=FGWardrive::status();
  const bool active=run.logging&&!run.suspended;
  // An occasional alternate smoking pose only while idle; ordinary active
  // scanning retains the approved neutral art and the faster visor sweep.
  if(!run.logging&&p.mood==CaseMood::Awake&&!strcmp(caseFaceName(mood),"awake")&&((now-moodAt)%24000UL)>=21000UL)p.art=faceByName("awake_2",mood);
  // Slow idle reflection, faster active sweep. Sleep has no lens sweep.
  const uint32_t phase=(now-moodAt)/(p.mood==CaseMood::Excited?100:active?150:360);
  p.lens=p.mood==CaseMood::Sleep?0:phase%15;
  if(p.mood==CaseMood::Sleep)p.smoke=0;
  // A new line starts a short visible speaking sequence; no audio or real
  // speech synthesis. Idle breathing and blinking continue after it settles.
  static char previousLine[160]={};
  static uint32_t speechAt=0,speechMs=0;
  if(dialogue&&strcmp(previousLine,dialogue)){
    snprintf(previousLine,sizeof(previousLine),"%s",dialogue);
    speechAt=now;speechMs=min(4800UL,900UL+strlen(previousLine)*65UL);
  }
  const uint32_t speechAge=now-speechAt;
  if(p.mood!=CaseMood::Grin&&p.blink!=2&&speechAge<speechMs&&((speechAge/140)%5==1||(speechAge/140)%5==3))p.mouth=1;
  const bool force=!valid||displayedFace==SIZE_MAX;
  const bool paletteChanged=displayedGrinInverse!=inverse;
  if(!force&&!paletteChanged&&displayedFace==mood&&last.art==p.art&&
     last.nod==p.nod&&last.lean==p.lean&&last.tear==p.tear&&last.tearY==p.tearY&&last.breath==p.breath&&last.blink==p.blink&&last.mouth==p.mouth&&last.expression==p.expression&&last.smoke==p.smoke&&last.mood==p.mood&&last.effect==p.effect&&last.lens==p.lens)return;
  // One unified goggles-down set, independent of whether a run is active.
  const bool tension=caseUsesGrit(p.mood);
  const NeuromancerArt& art=caseMoodArt(p);
  const bool original=&art==&CASE_MOOD_AWAKE||&art==&CASE_MOOD_GRIT;
  const CasePropSpec prop=caseProp(art);
  const int offsetX=(w-art.w)/2,offsetY=(h-art.h)/2;
  // Compose complete scanlines, then transfer only changed lines; there is
  // no separate clear/paint pass and no dynamic allocation or delay.
  uint16_t pixels[w];
  const bool oldSwap=tft.getSwapBytes();
  tft.setSwapBytes(true);
  tft.startWrite();
  for(int y=0;y<h;++y){
    uint8_t packed[rowBytes]={};
    // Keep the goggles and face rigid through y=68; the lower collar
    // absorbs the small movement. Never mirror the fixed trode headset.
    const int ay=y-offsetY;
    // Don't warp the new authored faces: keep their features and body pose
    // together during small head/shoulder motions.
    const int sy=original?ay-(ay<69?p.nod:(ay<86?-p.breath:0)):ay-p.nod-(ay>=76&&ay<92?p.breath:0);
    for(int x=0;x<w;++x){
      int sx=x-offsetX-(tension?5:0)-(original?(ay<69?p.lean:0):p.lean);
      if(p.tear&&ay>=p.tearY&&ay<p.tearY+3)sx-=p.tear;
      const bool fixedProp=casePropRegion(prop,sx,sy);
      const int sampleY=sy-(!original&&!fixedProp&&p.mouth&&caseNewLip(p,sx,sy)?1:0);
      bool on=false;
      if(sx>=0&&sx<art.w&&sampleY>=0&&sampleY<art.h){
        const uint32_t pos=(uint32_t)sampleY*art.w+sx;
        on=(pgm_read_byte(art.data+(pos>>3))&(0x80>>(pos&7)))!=0;
      }
      // The original face masks are calibrated for only the two old assets.
      // Applying them to different head angles would corrupt the new artwork.
      if(original){
        if(!fixedProp)on=caseExpressionPixel(on,sx,sy,p);
      }else {
        // A subtle cyan glint travels across lit visor pixels, without drawing
        // a line across black space or altering the illustrated silhouette.
        if(p.mood!=CaseMood::Sleep&&p.mood!=CaseMood::Broken&&p.mood!=CaseMood::Upload&&
           sx>=20&&sx<80&&sy>=23&&sy<45&&on&&sx==25+p.lens*3&&((sy+p.lens)%3==0))on=false;
        if(p.mood==CaseMood::Upload&&sy==(int)(p.effect*5+6)&&sx>=8&&sx<95)on=(sx%2==0);
      }
      // Only the smoke/ember animates, in the same source coordinate system
      // as the portrait. The paper stays fixed even during speech and glances.
      if(caseSmokePixel(prop,sx,sy,p.smoke))on=true;
      on=caseEffectPixel(on,x,y,p);
      if(on)packed[x>>3]|=(uint8_t)(0x80>>(x&7));
      pixels[x]=inverse&&x>=offsetX&&x<offsetX+art.w&&y>=offsetY&&y<offsetY+art.h?(on?C_BG:C_RED):(on?C_FG:C_BG);
    }
    if(force||paletteChanged||memcmp(previous[y],packed,rowBytes)!=0||
       (inverse&&last.art!=p.art)){
      tft.pushImage(L_PORTRAIT.x,L_PORTRAIT.y+y,w,1,pixels);
      memcpy(previous[y],packed,rowBytes);
    }
  }
  tft.endWrite();
  tft.setSwapBytes(oldSwap);
  if(force&&L_PORTRAIT.h>h)tft.fillRect(L_PORTRAIT.x,L_PORTRAIT.y+h,w,L_PORTRAIT.h-h,C_BG);
  displayedFace=mood;displayedGrinInverse=inverse;last=p;valid=true;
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
  // Keep the established startup grin/LED timing while animating other moods.
  const bool grinActive=strcmp(caseFaceName(currentFace),"grin")==0;
  const bool grinInverse=grinActive&&(
#ifdef FG_UI_TEST
    testFace ? testGrinInverse :
#endif
    FGBehavior::grinBlinkInverse());
  const auto run=FGWardrive::status();
  const char* transmission=run.gpsFault?"SAT LINK LOST // LOG HOLD":run.suspended?"SAT LINK // REACQUIRING":FGBehavior::message();
#ifdef FG_UI_TEST
  if(testMessage)transmission=testMessage;
#endif
  renderCase(grinInverse,transmission);
  char buf[48];
  // Page-specific live values; each statistic has an independent layout ID.
  renderGridPanel();
  // Home-screen GPS indicator, independent of the selected plugin.
  const int gpsState = run.gpsFault?0:run.suspended?1:FGGps::hasFreshFix()?2:1;
  if (displayedGpsState != gpsState) {
    // Compact location pin from the approved HUD; retain GPS fix colors.
    const int sx=L_GPS_X,sy=L_GPS_Y;
    const uint16_t color=gpsState==2?C_GREEN:(gpsState==1?C_AMBER:C_RED);
    tft.fillRect(sx,sy-2,18,17,C_BG);
    tft.drawCircle(sx+8,sy+3,4,color);
    tft.drawPixel(sx+8,sy+3,color);
    tft.drawLine(sx+4,sy+5,sx+8,sy+12,color);
    tft.drawLine(sx+12,sy+5,sx+8,sy+12,color);
    displayedGpsState = gpsState;
  }
  const auto link=FGDualCore::status();
  using L=FGDualCore::LinkState;
  const int c5State=link.link==L::Linked?3:link.link==L::Fault?1:link.link==L::Retrying?2:link.link==L::Connecting?((millis()/500)%2?2:4):0;
  if(displayedC5State!=c5State){
    tft.fillRect(231,7,21,17,C_BG);
    const uint16_t c=c5State==3?C_GREEN:c5State==2?C_AMBER:c5State==1?C_RED:C_DIM;
    tft.drawRoundRect(232,10,10,7,2,c);tft.drawRoundRect(241,14,10,7,2,c);
    tft.drawLine(239,16,244,14,c);
    displayedC5State=c5State;
  }
  // The button keeps its live touch action even if its text is hidden.
  const int wdState=run.suspended?(((millis()/500UL)%2)?2:3):run.logging?1:0;
  if(displayedWardriveState!=wdState){
    clearLayoutText(LT_operator_button);
    tft.fillRect(L_BUTTON.x,L_BUTTON.y,L_BUTTON.w,L_BUTTON.h,C_BG);
    const uint16_t edge=wdState==3?C_DIM:wdState?C_AMBER:L_BUTTON.color;
    tft.fillRect(L_BUTTON.x+1,L_BUTTON.y+1,L_BUTTON.w-2,L_BUTTON.h-2,wdState?C_BG:0x0200);
    drawLayoutBox(L_BUTTON,edge);
    if(!wdState)tft.fillTriangle(22,161,22,174,32,167,C_GREEN);
    // Paint the label once per state, preserving the play glyph and avoiding flicker.
    if(!L_TEXT[LT_operator_button].hide){
      const char* label=run.suspended?"HOLD":wdState?"END RUN":"RUN";
      tft.setTextColor(wdState?C_AMBER:C_GREEN,wdState?C_BG:0x0200);
      tft.drawCentreString(label,wdState?59:67,160,2);
    }
    displayedWardriveState=wdState;
  }
  drawLayoutTime(LT_session_timer,"",run.elapsedMs);
  // Pack the telemetry from the right edge with equal gaps. Recalculate
  // the message limit when a value changes width (for example MEM:99K).
  const auto footerSD=FGStorage::snapshot();
  const auto footerDB=FGAPDB::status();
  const char* sdText=hudSDStatus(footerSD,footerDB);
  char fields[3][24];
  snprintf(fields[0],sizeof(fields[0]),"CH:%02u",(unsigned)state.channel);
  snprintf(fields[1],sizeof(fields[1]),"SD:%s",sdText);
  snprintf(fields[2],sizeof(fields[2]),"MEM:%luK",(unsigned long)(ESP.getFreeHeap()/1024UL));
  const LayoutTextId ids[]={LT_footer_ch,LT_footer_sd,LT_footer_mem};
  tft.setTextSize(1);tft.setTextDatum(TL_DATUM);
  int right=L_TEXT[LT_footer_mem].x,left=right;
  constexpr int gap=8;
  int positions[3]={};
  char telemetry[80]={};
  bool any=false;
  for(int i=2;i>=0;--i){
    if(L_TEXT[ids[i]].hide)continue;
    if(any)left-=gap;
    left-=tft.textWidth(fields[i],1);
    positions[i]=left;any=true;
  }
  snprintf(telemetry,sizeof(telemetry),"%s|%s|%s",
    L_TEXT[ids[0]].hide?"":fields[0],L_TEXT[ids[1]].hide?"":fields[1],L_TEXT[ids[2]].hide?"":fields[2]);
  const bool footerChanged=strcmp(displayedFooterTelemetry,telemetry)!=0||footerTelemetryLeft!=left;
  if(footerChanged){
    if(footerTelemetryLeft!=left)clearLayoutText(LT_footer_message);
    const int start=min(footerTelemetryLeft,left);
    if(right>start)tft.fillRect(start,L_TEXT[LT_footer_mem].y,right-start,tft.fontHeight(1),C_BG);
    footerTelemetryLeft=left;
    snprintf(displayedFooterTelemetry,sizeof(displayedFooterTelemetry),"%s",telemetry);
  }
  const auto& msg=L_TEXT[LT_footer_message];
  drawLayoutText(LT_footer_message,transmission,max(1,left-msg.x-4));
  if(footerChanged){
    for(int i=0;i<3;++i){
      if(L_TEXT[ids[i]].hide)continue;
      tft.setTextColor(i==1&&!strcmp(sdText,"ERR")?C_RED:L_TEXT[ids[i]].color,C_BG);
      tft.drawString(fields[i],positions[i],L_TEXT[LT_footer_mem].y,1);
    }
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
}

static uint32_t lastAPDBReport = 0;
static uint32_t lastLog = 0;

static void pollCore() {
  FGCore::tick();
  state = FGCore::snapshot();
  FGRFIntel::tick();
  const auto live=FGRFIntel::status();
  state.activeAPs=live.wifi;
  state.strongestRSSI=live.strongestRSSI;
  state.strongestChannel=live.strongestChannel;
  memcpy(state.strongestSSID,live.strongestSSID,sizeof(state.strongestSSID));
  nearby = state.activeAPs;
  strongest = state.strongestRSSI;
  totalUnique = state.uniqueAPs;
  newLast = state.newAPs;  // cumulative since boot, tracking capacity 128
  cycles = state.frames / 100; // coarse heartbeat for low-flicker footer
  scanInProgress = state.running;
  const uint32_t now = millis();
  // Green confirms successful run transitions or explicit LED diagnostics.
  // No LED pulse for ordinary radio traffic.
  const uint32_t completed = FGHandshake::status().complete;
  if (completed != previousHandshakeComplete) {
    previousHandshakeComplete = completed;
    // LED fires when the saved-completion event is consumed below, not from counters.
  }
  if(FGUpload::takeAccepted()){uploadLedAt=now;uploadLedActive=FGPlugins::ledEnabled();}
  const uint32_t uploadAge=now-uploadLedAt;
  if(uploadAge>=540UL||!FGPlugins::ledEnabled())uploadLedActive=false;
  const bool captureFlash = FGPlugins::ledEnabled() &&
      ((handshakeLedUntil && (int32_t)(handshakeLedUntil - now) > 0) ||
       (uploadLedActive&&(uploadAge<180UL||(uploadAge>=360UL&&uploadAge<540UL))));
  digitalWrite(CYD_LED_GREEN, captureFlash ? LOW : HIGH);
  // Red LED tracks the same inverse phase as the portrait; never remains latched on.
  updateRedLED(now);
  updateBlueLED(now);
  FGBehavior::update(state, !FGIntrusion::active());
  const char* behaviorFace=FGBehavior::face();
  const char* mood = (FGPlugins::moodsEnabled() || strcmp(behaviorFace,"grin")==0) ? behaviorFace : "awake";
  currentFace = faceByName(FGWardrive::status().suspended?"angry":mood);
#ifdef FG_UI_TEST
  if(testFace)currentFace=faceByName(testFace);
#endif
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

static bool touchCalibrationRequested=false;
static bool touchTrace=false;
void setup() {
  Serial.begin(115200);
  Serial.printf("[BOOT] reset_reason=%d free_heap=%u\n",(int)esp_reset_reason(),(unsigned)ESP.getFreeHeap());
  Serial.flush();
  pinMode(21, OUTPUT);
  digitalWrite(21, HIGH);
  digitalWrite(CYD_LED_RED,HIGH);
  pinMode(CYD_LED_RED,OUTPUT);
  digitalWrite(CYD_LED_GREEN,HIGH);
  pinMode(CYD_LED_GREEN,OUTPUT);
  digitalWrite(CYD_LED_BLUE,HIGH);
  pinMode(CYD_LED_BLUE,OUTPUT);
  tft.init();
  tft.setRotation(1);
  tft.invertDisplay(false); // ACCEPTED CYD ILI9341 hardware result
  currentFace = faceByName("awake");
  Serial.println("[GRID RUNNER] V0.27 // MEMORY VALIDATION");
  // Boot terminal: real initialization stages plus cosmetic deck dialogue.
  FGDeck::begin();
  FGPlugins::begin();
  // Plugin initialization clears RGB outputs; assert steady boot blue afterwards.
  digitalWrite(CYD_LED_BLUE,FGPlugins::ledEnabled()?LOW:HIGH);
  FGDualCore::begin();
  tft.fillScreen(C_BG);
  tft.drawRect(3,3,314,234,C_FG);
  tft.setTextColor(C_FG,C_BG);
  // Approved ASCII mark: hashes and negative space only.
  static const char* const onoSendai[] = {
    "     #####      ",
    "   ####### ###  ",
    "  ######## ### #",
    " ######### ### ##",
    " ####  ### ### ##",
    "#### # ### ### ###",
    "###  # ### ### ###",
    "### ## ### ### ###",
    "### ## ### ### ###",
    " ### ## ## ######",
    "  ## ## ########",
    "   # ## #######",
    "     ## #####"
  };
  for(uint8_t y=0;y<sizeof(onoSendai)/sizeof(onoSendai[0]);++y){
    for(uint8_t x=0;onoSendai[y][x];++x){
      if(onoSendai[y][x]=='#')tft.drawChar(16+(x*11)/2,8+(y*34)/5,'#',C_FG,C_BG,1);
    }
  }
  tft.drawCentreString("O N O - S E N D A I",211,22,1);
  tft.drawCentreString("GRID // RUNNER",211,42,2);
  tft.setTextColor(C_WHITE,C_BG);
  tft.drawCentreString("v0.27",211,65,1);
  tft.setTextColor(C_FG,C_BG);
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
  typePrompt("LOGIN: ",FGDeck::operatorName(),108);
  typePrompt("PASSWORD: ","******",130);
  blinkCursor(20,150,1);
  tft.fillRect(18,150,10,15,C_BG);
  tft.drawRect(18,162,284,12,C_FG);
  constexpr uint8_t bootSteps=10;
  const char* history[5]={};
  uint8_t step=0;
  auto bootLine=[&](const char* line) {
    for(int i=0;i<4;++i)history[i]=history[i+1];
    history[4]=line;
    ++step;
    tft.fillRect(20,164,280*step/bootSteps,8,C_FG);
    tft.fillRect(15,181,290,40,C_BG);
    tft.setTextColor(C_FG,C_BG);
    for(int i=0;i<5;++i)if(history[i]){
      tft.drawString(">",18,181+i*8,1);
      tft.drawString(history[i],32,181+i*8,1);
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
  FGHandshake::setIntelObserver(FGAPDB::observeIntel);
  FGHandshake::setCaptureScope(FGAPDB::intelAuthorized);
  FGRunIntel::begin();
  FGFiles::begin();
  FGUpload::begin();
  bootLine("GRID / STORAGE SERVICES INIT");
  bootLine("ALIGNING CHROME SYNAPSES...");
  bootLine("SYNCING CONSOLE COWBOY MATRIX...");
  bootLine("TUNING GHOST FREQUENCIES...");
  bootLine("JACKING INTO THE GRID...");
  tft.setTextColor(coreReady?C_FG:C_WHITE,C_BG);
  tft.drawCentreString(coreReady?"SYSTEM ONLINE":"SYSTEM / RF OFFLINE",160,224,1);
  delay(1500);
  renderFrame();
  renderChanged();
  digitalWrite(CYD_LED_BLUE,HIGH); // Boot complete; release to ICEBREAKER controller.
}

#ifdef FG_UI_TEST
// Presentation-only test sequences: never modify radio counters or storage records.
struct UiTestStep { const char* face; const char* message; uint32_t ms; int8_t overlay; };
static const UiTestStep moodTests[]={
 {"awake","TEST // AWAKE",6500,-1},{"awake_2","TEST // AWAKE 2",6500,-1},
 {"grin","New run on the grid.",3500,-1},{"happy","TEST // HAPPY",3000,-1},
 {"look_l","TEST // LOOK LEFT",3000,-1},{"look_r","TEST // LOOK RIGHT",3000,-1},
 {"sleep","TEST // SLEEP",8500,-1},{"angry","TEST // ANGRY",3000,-1},
 {"bored","TEST // BORED",6500,-1},{"sad","TEST // SAD",4500,-1},
 {"lonely","TEST // LONELY",6500,-1},{"broken","TEST // BROKEN",4500,-1},
 {"upload","TEST // UPLOAD",2000,-1},{"upload1","TEST // UPLOAD 1",2000,-1},
 {"upload2","TEST // UPLOAD 2",2000,-1},{"ice","TEST // ICE",3000,-1},
 {"grit","TEST // GRIT",4000,-1},{"curious","TEST // CURIOUS",4000,-1},{"excited","TEST // EXCITED",4000,-1}};
static const UiTestStep dialogueTests[]={
 {"awake","Jacking in ... online!",6000,-1},{"grin","New run on the grid.",3500,-1},
 {"happy","So much data out there!",6000,-1},{"happy","This deck sings.",6000,-1},
 {"look_l","Curious architecture.",6000,-1},{"happy","Free the data.",6000,-1},
 {"awake","My crime was curiosity.",6000,-1},{"angry","Bad day in Chiba.",6000,-1},
 {"broken","That went badly.",6000,-1},{"bored","NULL SIGNAL.",6000,-1},
 {"awake","Scanning the grid",6000,-1},{"awake","Good hunting, cowboy.",6000,-1},
 {"sad","Chiba blues.",6000,-1},
 {"sad","Nothing but dead circuits.",6000,-1},
 {"sad","The matrix feels cold.",6000,-1},
 {"sad","Even the Sprawl goes quiet.",6000,-1},
 {"lonely","Just me and the deck.",6000,-1},
 {"lonely","Anybody in the matrix?",6000,-1},
 {"lonely","Even Dixie would be company.",6000,-1},
 {"lonely","Alone in the Sprawl.",6000,-1},
 {"sleep","Drifting into simstim.",6000,-1},
 {"sleep","Later, cowboy.",6000,-1},
 {"sleep","Dreaming in cyberspace.",6000,-1},
 {"sleep","Going flatline for a while.",6000,-1},
 {"awake","Back in the matrix.",6000,-1},
 {"awake","Chiba never sleeps.",6000,-1},
 {"awake","Jack me back in.",6000,-1},
 {"awake","Simstim's over.",6000,-1},
 {"upload","Feeding the matrix.",6000,-1},
 {"upload1","Data on the wire.",6000,-1},
 {"upload2","Sending it into the Sprawl.",6000,-1},
 {"upload","The construct lives on.",6000,-1},
 {"ice","ICE shattered.",6000,-1},
 {"ice","Wintermute would approve.",6000,-1},
 {"ice","Another layer of ICE gone.",6000,-1},
 {"ice","Clean break, cowboy.",6000,-1},
 {"happy","The Sprawl is singing.",6000,-1},
 {"happy","Pure cyberspace, cowboy.",6000,-1},
 {"happy","Dixie, you seeing this?",6000,-1},
 {"happy","The matrix is wide open.",6000,-1},
 {"grin","Chiba, here we come.",6000,-1},
 {"grin","Let's ride the matrix.",6000,-1},
 {"grin","Time to jack in, cowboy.",6000,-1},
 {"angry","Cheap Chiba hardware.",6000,-1},
 {"angry","This deck is choking.",6000,-1},
 {"angry","Too much noise in the matrix.",6000,-1},
 {"broken","Flatlined in the Sprawl.",6000,-1},
 {"broken","My deck's gone dark.",6000,-1},
 {"broken","Get me out of simstim.",6000,-1},
 {"bored","Molly would've left by now.",6000,-1},
 {"bored","Not even a ghost in here.",6000,-1},
 {"bored","Dead air in Chiba.",6000,-1}};
static const UiTestStep overlays[]={
 {nullptr,nullptr,0,0},{nullptr,nullptr,0,1},{nullptr,nullptr,0,2},{nullptr,nullptr,0,3},{nullptr,nullptr,0,4}};
static const UiTestStep randomIncursion={nullptr,nullptr,0,5};
static const UiTestStep faultTests[]={{nullptr,nullptr,0,6},{nullptr,nullptr,0,7}};
static const UiTestStep* testSteps=nullptr;
static size_t testCount=0,testIndex=0;
static uint32_t testAt=0;
static bool testStarted=false,testAll=false;
static uint8_t testGroup=0;
static void stopUiTest(){
  testSteps=nullptr;testFace=nullptr;testMessage=nullptr;testGrinInverse=false;
  testStarted=false;testAll=false;FGIntrusion::cancelPreview();
  Serial.println("[UI TEST] stopped / normal HUD");
}
static void startUiTest(const UiTestStep* steps,size_t count){
  testSteps=steps;testCount=count;testIndex=0;testStarted=false;
  testFace=nullptr;testMessage=nullptr;testGrinInverse=false;
}
static void tickUiTest(){
  if(!testSteps)return;
  const uint32_t now=millis();
  const auto& s=testSteps[testIndex];
  if(!testStarted){
    if(FGIntrusion::active())return;
    testFace=s.face;testMessage=s.message;testAt=now;testStarted=true;
    Serial.printf("[UI TEST] step %u/%u %s %s overlay=%d\n",(unsigned)testIndex+1,(unsigned)testCount,s.face?s.face:"",s.message?s.message:"",(int)s.overlay);
    if(s.overlay==4)FGIntrusion::previewIce();
    else if(s.overlay==5)FGIntrusion::preview();
    else if(s.overlay>=6)FGIntrusion::startFault(s.overlay==7,true);
    else if(s.overlay>=0)FGIntrusion::previewCharacter(s.overlay);
    return;
  }
  testGrinInverse=s.face && !strcmp(s.face,"grin") && (uint32_t)(now-testAt)<3000 && ((now-testAt)/500)%2;
  if(s.overlay>=0 ? FGIntrusion::active() : (uint32_t)(now-testAt)<s.ms)return;
  // Leave normal restoration visible before starting the next overlay.
  if(s.overlay>=0 && (uint32_t)(now-testAt)<18000 && s.overlay!=4 && s.overlay<6)return;
  if(s.overlay>=6 && (uint32_t)(now-testAt)<5000)return;
  if(s.overlay==4 && (uint32_t)(now-testAt)<6000)return;
  testFace=nullptr;testMessage=nullptr;testGrinInverse=false;testStarted=false;
  if(++testIndex<testCount)return;
  if(testAll && testGroup==0){testGroup=1;startUiTest(dialogueTests,sizeof(dialogueTests)/sizeof(*dialogueTests));}
  else if(testAll && testGroup==1){testGroup=2;startUiTest(overlays,5);}
  else if(testAll && testGroup==2){testGroup=3;startUiTest(faultTests,2);}
  else {stopUiTest();Serial.println("[UI TEST] sequence complete");}
}
static void uiTestCommand(const char* cmd){
  if(!strcmp(cmd,"rf stats")||!strcmp(cmd,"c5 survey")){
    // One published sample: no extra acquisition, allocations, or SD writes.
    const auto s=FGRFIntel::status();
    const auto printSource=[](const char* name,const FGRFIntel::Source& v){
      const char* status=v.off?"OFF":!v.available?"UNAVAILABLE":!v.fresh?"STALE/REJECTED":v.partial?"PARTIAL":"FRESH";
      Serial.printf("[RF STATS] %-10s records=%u included=%u sources=%u age_ms=%lu state=%s partial=%u\n",
        name,(unsigned)v.records,(unsigned)(v.fresh?v.records:0),(unsigned)v.sources,(unsigned long)v.ageMs,status,(unsigned)v.partial);
    };
    printSource("CYD",s.local);
    printSource("ARRAY_2G",s.wifi2g);
    printSource("ARRAY_5G",s.wifi5g);
    // BLE is coverage metadata (all fresh BLE workers), not a Wi-Fi contribution.
    printSource("ARRAY_BLE",s.ble);
    // Per-worker cached snapshots and the profile window (P5.2F).
    const auto a=FGDualCore::arrayStatus();
    Serial.printf("[RF STATS] window=%s profile=%s/%s workers=%u assigned=%u\n",GridCydRecords::stateName((GridProfile::State)s.window),
      arrayProfileName(a.desired),arrayProfileName(a.effective),(unsigned)a.workers,(unsigned)a.assigned);
    GridCydRecords::Snapshot w[GridIngest::CydCache::Buffers];
    const unsigned wn=FGArrayRecords::entries(7,w,GridIngest::CydCache::Buffers);
    for(unsigned i=0;i<wn;++i)Serial.printf("[RF STATS] worker=%08lX role=%u gen=%lu survey=%lu records=%u age_ms=%lu fresh=%u truncated=%u\n",
      (unsigned long)(w[i].worker&0xffffffffULL),(unsigned)w[i].role,(unsigned long)w[i].generation,(unsigned long)w[i].survey,
      (unsigned)w[i].count,(unsigned long)w[i].ageMs,(unsigned)w[i].fresh,(unsigned)w[i].truncated);
    const unsigned raw=(s.local.fresh?s.local.records:0)+(s.wifi2g.fresh?s.wifi2g.records:0)+(s.wifi5g.fresh?s.wifi5g.records:0);
    Serial.printf("[RF STATS] wifi_raw=%u wifi_unique=%u duplicates=%u status=%s\n",
      raw,(unsigned)s.wifi,raw>=s.wifi?raw-s.wifi:0,s.partial?"PARTIAL":"LIVE");
    Serial.printf("[RF STATS] strongest_valid=%u strongest_ch=%u strongest_rssi=%d hud_ap=%u\n",
      (unsigned)(s.wifi!=0),(unsigned)s.strongestChannel,(int)s.strongestRSSI,(unsigned)state.activeAPs);
    const auto run=FGRunIntel::status();const auto db=FGAPDB::status();
    Serial.printf("[RF STATS] session_wifi=%lu session_ble=%lu lifetime_wifi=%lu (existing stores)\n",
      (unsigned long)run.wifi,(unsigned long)run.ble,(unsigned long)db.uniqueCommitted);
    Serial.printf("[RF STATS] heap_free=%u internal_free=%u internal_largest=%u\n",
      (unsigned)ESP.getFreeHeap(),(unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),
      (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT));
    return;
  }
  if(!strcmp(cmd,"touch status")){Serial.printf("[TOUCH] calibration=%s\n",FGTouch::calibrated()?"VALID":"MISSING");return;}
  if(!strcmp(cmd,"touch trace")){touchTrace=!touchTrace;Serial.printf("[TOUCH] trace=%s\n",touchTrace?"ON":"OFF");return;}
  if(!strcmp(cmd,"touch calibrate")){
    if(FGWardrive::status().logging){Serial.println("[TOUCH] End run before recalibrating");return;}
    touchCalibrationRequested=true;Serial.println("[TOUCH] Calibration requested; follow on-screen targets");return;
  }
  if(!strcmp(cmd,"test help")){Serial.println("rf stats | c5 survey (alias) | test moods | mood <name> | dialogue | incursion | incursions | molly | dixie | wintermute | neuromancer | ice | dissolve | blackice | storage | green | red | redraw | blue | gpio17 | all | stop");return;}
  if(!strcmp(cmd,"test stop")){redTestUntil=0;handshakeLedUntil=0;if(blueLedUntil){digitalWrite(CYD_LED_BLUE,HIGH);blueLedUntil=0;}stopUiTest();updateRedLED(millis());return;}
  if(strncmp(cmd,"test ",5))return;
  if(FGWardrive::status().logging || FGPlugins::inSettings() || FGKeyboard::active() || FGIntrusion::active() || testSteps){
    Serial.println("[UI TEST] busy: end run, close settings or stop current test first");return;
  }
  const char* name=cmd+5;
  if(!strcmp(name,"gpio17") || !strcmp(name,"blue")){
    Serial.printf("[LED TEST] GPIO17 enabled=%s (3s)\n",FGPlugins::ledEnabled()?"YES":"NO");
    if(FGPlugins::ledEnabled()){
      redTestUntil=0;handshakeLedUntil=0;updateRedLED(millis());digitalWrite(CYD_LED_GREEN,HIGH);
      digitalWrite(CYD_LED_BLUE,HIGH);pinMode(CYD_LED_BLUE,OUTPUT);
      blueLedUntil=millis()+3000UL;digitalWrite(CYD_LED_BLUE,LOW);
      Serial.println("[LED TEST] GPIO17 ON");
    }
    return;
  }
  if(!strcmp(name,"redraw")){
    // Idle-only bench diagnostic: bypass mood, plugin and timed LED controller.
    digitalWrite(CYD_LED_GREEN,HIGH);digitalWrite(CYD_LED_BLUE,HIGH);
    pinMode(CYD_LED_RED,OUTPUT);
    digitalWrite(CYD_LED_RED,LOW);
    Serial.printf("[LED RAW] GPIO4 LOW read=%d; observe for 3 seconds\n",digitalRead(CYD_LED_RED));
    delay(3000);
    digitalWrite(CYD_LED_RED,HIGH);
    Serial.printf("[LED RAW] GPIO4 HIGH read=%d; test complete\n",digitalRead(CYD_LED_RED));
    redTestUntil=0;handshakeLedUntil=0;blueLedUntil=0;
    return;
  }
  if(!strcmp(name,"red")){
    Serial.printf("[LED TEST] RED GPIO=%u enabled=%s (2s)\n",(unsigned)CYD_LED_RED,FGPlugins::ledEnabled()?"YES":"NO");
    if(FGPlugins::ledEnabled()){redTestUntil=millis()+2000UL;pinMode(CYD_LED_RED,OUTPUT);updateRedLED(millis());}
    return;
  }
  if(!strcmp(name,"green")){
    Serial.printf("[LED TEST] GREEN GPIO=%u enabled=%s (2s)\n",(unsigned)CYD_LED_GREEN,FGPlugins::ledEnabled()?"YES":"NO");
    if(FGPlugins::ledEnabled()){pinMode(CYD_LED_GREEN,OUTPUT);handshakeLedUntil=millis()+2000UL;digitalWrite(CYD_LED_GREEN,LOW);}
    return;
  }
  if(!strncmp(name,"mood ",5)){
    // Preview a single existing mood long enough to see several motion cycles.
    const int face=faceByName(name+5,-1);
    if(face<0){Serial.println("[UI TEST] unknown mood; use test moods");return;}
    static UiTestStep single;
    single={caseFaceName(face),"TEST // CASE ANIMATION",15000,-1};
    startUiTest(&single,1);return;
  }
  if(!strcmp(name,"moods")||!strcmp(name,"all")){
    testAll=!strcmp(name,"all");testGroup=0;startUiTest(moodTests,sizeof(moodTests)/sizeof(*moodTests));return;}
  if(!strcmp(name,"dialogue")){startUiTest(dialogueTests,sizeof(dialogueTests)/sizeof(*dialogueTests));return;}
  if(!strcmp(name,"incursion")){startUiTest(&randomIncursion,1);return;}
  if(!strcmp(name,"incursions")){startUiTest(overlays,4);return;}
  if(!strcmp(name,"blackice")){startUiTest(faultTests,1);return;}
  if(!strcmp(name,"storage")){startUiTest(faultTests+1,1);return;}
  const char* names[]={"molly","dixie","wintermute","neuromancer","ice"};
  for(int i=0;i<5;++i)if(!strcmp(name,names[i])||(i==4&&!strcmp(name,"dissolve"))){startUiTest(overlays+i,1);return;}
  Serial.println("[UI TEST] unknown command; use test help");
}
static void pollUiTestSerial(){
  static char line[64];static size_t len=0;static bool overflow=false;
  while(Serial.available()){
    const char ch=(char)Serial.read();
    if(ch=='\r'||ch=='\n'){if(len&&!overflow){line[len]=0;uiTestCommand(line);}len=0;overflow=false;}
    else if(len<sizeof(line)-1&&!overflow)line[len++]=ch;
    else overflow=true;
  }
}
#endif

// Ten one-second bins approximate a rolling ten-second overload window.
static void pollFaultAlerts(bool allow){
 static uint32_t bins[10]={},at=0,prev=0,lastBlack=0,lastMinor=0;
 static uint8_t slot=0;
 static bool initialized=false,blackSeen=false,minorSeen=false,storagePending=false,priorStorage=false;
 const uint32_t now=millis();
 if(!initialized){initialized=true;at=now;prev=state.dropped;}
 uint32_t steps=(now-at)/1000UL;
 if(steps>=10){memset(bins,0,sizeof(bins));slot=0;at+=steps*1000UL;}
 else while(steps--){slot=(slot+1)%10;bins[slot]=0;at+=1000UL;}
 bins[slot]+=state.dropped-prev;prev=state.dropped;
 uint32_t total=0;for(auto n:bins)total+=n;
 const auto sd=FGStorage::snapshot();const auto db=FGAPDB::status();
 const bool fault=sd.fault||sd.blocked||db.fault;
 if(fault&&!priorStorage)storagePending=true;
 if(!fault&&priorStorage){storagePending=false;FGBehavior::storageRecovered();}
 priorStorage=fault;
 if(!allow || FGIntrusion::active())return;
 if(storagePending && FGIntrusion::startFault(true,false)){storagePending=false;return;}
 if(total>=100 && (!blackSeen || now-lastBlack>=120000UL)){
   if(FGIntrusion::startFault(false,false)){blackSeen=true;lastBlack=now;minorSeen=true;lastMinor=now;}
 }else if(total>=20 && total<100 && (!minorSeen || now-lastMinor>=60000UL)){
   minorSeen=true;lastMinor=now;FGBehavior::packetOverload();
 }
}
static bool presentGpsWarning(){
  const auto run=FGWardrive::status();
  if(run.warningSequence!=gpsWarningSeen){
    gpsWarningSeen=run.warningSequence;
    // GPS loss/recovery is nonmodal: header and comms report status, never steal the screen.
    if(run.warning==2||run.warning==3)return false;
    gpsWarningCode=run.warning;gpsWarningAt=millis();
    gpsWarningPhase=-1;gpsWarningDrawn=true;
    FGIntrusion::yieldToGpsWarning();
#ifdef FG_UI_TEST
    if(testSteps)stopUiTest();
#endif
    if(FGKeyboard::active())FGKeyboard::cancel();
    if(FGPlugins::inSettings())FGPlugins::closeSettings();
    wasSettings=false;
    renderFrame();
    const bool recovery=gpsWarningCode==3;
    const uint16_t edge=recovery?C_GREEN:C_RED;
    tft.fillRect(L_RF.x,L_RF.y,L_RF.w,L_RF.h,C_BG);
    tft.drawRect(L_RF.x,L_RF.y,L_RF.w,L_RF.h,edge);
    tft.fillRect(131,37,175,22,recovery?0x0320:0x7800);
    tft.setTextColor(C_WHITE,recovery?0x0320:0x7800);
    tft.drawCentreString(recovery?"SYSTEM // RECOVERY":"SYSTEM // WARNING",218,42,2);
    tft.setTextColor(edge,C_BG);
    tft.drawCentreString(recovery?"SAT LINK RESTORED":gpsWarningCode==4?"LINK BLOCKED":gpsWarningCode==1?"SAT LINK OFFLINE":"SAT LINK LOST",218,75,2);
    tft.drawCentreString(recovery?"GRID RUN RESUMED":gpsWarningCode==4?"GRID RUN STILL OPEN":gpsWarningCode==1?"GRID RUN DENIED":"GRID RUN SUSPENDED",218,99,1);
    tft.drawFastHLine(137,120,162,edge);
    tft.drawCentreString(recovery?"COORDINATES LOCKED":gpsWarningCode==4?"END RUN FIRST":"LOGGING HALTED",218,133,2);
    tft.drawCentreString(recovery?"BACK ON THE GRID":gpsWarningCode==4?"ERR_LINK_001":gpsWarningCode==1?"ERR_GPS_001":"ERR_GPS_002",218,160,1);
    tft.drawCentreString(recovery?"SESSION RESUMED":gpsWarningCode==4?"THEN ENABLE WEB":"AWAITING SATELLITES",218,181,1);
    tft.fillRect(10,216,300,20,C_BG);
    tft.setTextColor(edge,C_BG);
    tft.drawString(recovery?"CASE // Back in the matrix.":gpsWarningCode==4?"CASE // Close the run first.":gpsWarningCode==1?"CASE // No coordinates. No run.":"CASE // We've lost our coordinates.",12,219,1);
  }
  if(gpsWarningActive()){
    const int phase=gpsRedPhase(millis())?1:0;
    if(phase!=gpsWarningPhase){
      gpsWarningPhase=phase;
      tft.fillRect(L_PORTRAIT.x,L_PORTRAIT.y,L_PORTRAIT.w,L_PORTRAIT.h,C_BG);
      drawFace(gpsWarningCode==3?CASE_MOOD_HAPPY:CASE_MOOD_ANGRY,phase!=0);
    }
    updateRedLED(millis());
    return true;
  }
  if(gpsWarningDrawn){
    gpsWarningDrawn=false;gpsWarningCode=0;
    renderFrame();displayedFace=SIZE_MAX;displayedGpsState=-1;displayedWardriveState=-1;displayedPage=255;
    updateRedLED(millis());
  }
  return false;
}
// Standalone tool shell: no persistence or active session in NETRUNNER.
static uint8_t toolPage=0; // 0=GRID RUNNER, 2=SENSE/NET launcher, other IDs=tools
static uint8_t paintedTool=255;
static bool viewSelector=false;
static uint8_t detailPage=0,detailOwner=0;
static FGAccessPoint surveyAP[24];
static size_t surveyCount=0;
static uint8_t fileOffset=0;
static char deleteCsvName[25]={};
static const char* fileNotice=nullptr;
static bool surveyFrozen=false;
static uint32_t reconStarted=0,reconFrames=0,reconBeacons=0,reconDrops=0,reconElapsed=0;
static bool reconRunning=false;
static FGSnapshot reconEnd;
static uint8_t homeIceView=0;
static uint8_t ghostView=0; // LIVE, WATCHLIST, EVENTS
static uint8_t windowPage(uint8_t p){switch(p){case 5:case 11:return 3;case 13:case 8:return 9;case 4:return 15;default:return p;}}
static uint8_t groupTabs(uint8_t p){switch(windowPage(p)){case 3:case 9:case 16:return 3;case 15:return 2;default:return 1;}}
static uint8_t groupIndex(uint8_t p){switch(p){case 16:return ghostView;case 5:case 13:case 4:return 1;case 11:case 8:return 2;default:return 0;}}
static uint8_t groupTabPage(uint8_t p,uint8_t index){
  switch(windowPage(p)){
    case 3:return index==0?3:index==1?5:11;
    case 9:return index==0?9:index==1?13:8;
    case 15:return index==0?15:4;
    default:return p;
  }
}
static const char* groupTabLabel(uint8_t p,uint8_t index){
  switch(windowPage(p)){
    case 3:return index==0?"SPECTRUM":index==1?"SIGNAL":"SURVEY";
    case 9:return index==0?"LIVE APs":index==1?"LOCAL LINK":"ARRAY CONTROL";
    case 15:return index==0?"OVERWATCH":"ICE WATCH";
    case 16:return index==0?"LIVE":index==1?"WATCHLIST":"EVENTS";
    default:return "";
  }
}
struct OverwatchEvent {uint32_t at;const char* message;uint16_t color;};
static OverwatchEvent owEvents[24];
static uint8_t owHead=0,owCount=0;
static uint32_t owLast=0,owAlerts=0,owDrops=0;
static bool owGps=false,owSd=false,owFault=false,owRadio=false,owNode=false,owLow=false,owActive=false;
static uint8_t owOffset=0;
static void owPush(const char* message,uint16_t color){
  owEvents[owHead]={millis(),message,color};owHead=(owHead+1)%24;if(owCount<24)++owCount;
  Serial.printf("[OVERWATCH] %s\n",message);
}
static const OverwatchEvent& owEvent(uint8_t i){return owEvents[(owHead+23-i)%24];}
static void owTick(){
  if(!toolPage||toolPage==10){owActive=false;return;}
  const uint32_t now=millis();if(owActive && now-owLast<500)return;owLast=now;
  const auto rf=FGCore::rfView();const auto sd=FGStorage::snapshot();const auto db=FGAPDB::status();
  const auto node=FGDualCore::status();
  const bool gps=FGGps::hasFreshFix(),present=sd.present,fault=sd.fault||db.fault,
    radio=state.running&&!rf.paused,linked=node.verified||(!node.keyReady&&node.enabled&&node.count&&now-node.lastSeen<15000),
    low=ESP.getFreeHeap()<30000;
  if(!owActive){
    owActive=true;owOffset=0;owHead=owCount=0;owDrops=state.dropped;owPush("Monitoring session opened",C_FG);
  }else{
    if(rf.alerts!=owAlerts && rf.alerts>owAlerts)owPush("RF disconnect anomaly",C_AMBER);
    if(gps!=owGps)owPush(gps?"GPS fix restored":"GPS fix unavailable",gps?C_GREEN:C_AMBER);
    if(present!=owSd)owPush(present?"SD storage available":"SD storage unavailable",present?C_GREEN:C_AMBER);
    if(fault!=owFault)owPush(fault?"Storage fault reported":"Storage fault cleared",fault?C_RED:C_GREEN);
    if(radio!=owRadio)owPush(radio?"RF monitor online":"RF monitor paused",radio?C_GREEN:C_AMBER);
    if(linked!=owNode)owPush(linked?"Array bridge verified":"Array bridge unavailable",linked?C_GREEN:C_AMBER);
    if(low!=owLow)owPush(low?"Low free heap":"Free heap recovered",low?C_AMBER:C_GREEN);
    if(state.dropped>owDrops && state.dropped-owDrops>=50){owPush("RF queue drops increased",C_AMBER);owDrops=state.dropped;}
    else if(state.dropped<owDrops)owDrops=state.dropped;
  }
  if(owCount==1 && !owActive)owDrops=state.dropped;
  owAlerts=rf.alerts;owGps=gps;owSd=present;owFault=fault;owRadio=radio;owNode=linked;owLow=low;
}
static bool detailDirty=false;
static uint8_t spectrumChannel=0;
static uint8_t toolSignalChannel=0;
static uint32_t toolPaintAt=0;
// Nonblocking terminal compositor. No sprite allocation or radio/SD changes.
static uint8_t terminalShown=0, terminalTarget=0, terminalFrame=255;
static uint32_t terminalStarted=0;
static const char* const terminalNames[]={"GRID RUNNER","","SENSE/NET","RF INTEL","ICE WATCH","RF INTEL","GEO INTEL","NET INTEL","ARRAY CONTROL","NET INTEL","DATA VAULT","RECON","DECK CONTROL","DECK CONTROL","NET INTEL","BLACK ICE // OVERWATCH","GHOST SIGNAL","DIXIE // ROM CONSTRUCT"};
static bool terminalTransition(uint8_t target){
  if(terminalTarget!=target){
    terminalTarget=target;terminalStarted=millis();terminalFrame=255;
  }
  if(terminalShown==target && terminalFrame==255)return false;
  const uint32_t age=millis()-terminalStarted;
  const bool closing=target<terminalShown;
  if(age>=180){
    terminalShown=target;terminalFrame=255;paintedTool=255;return false;
  }
  const uint8_t frame=age/45;
  if(frame==terminalFrame)return true;
  terminalFrame=frame;
  tft.setTextSize(1);tft.setTextDatum(TL_DATUM);
  tft.fillScreen(C_BG);
  const int step=closing?max(1,4-(int)frame):min(4,(int)frame+1);
  const int w=78*step,h=57*step,x=(320-w)/2,y=(240-h)/2;
  tft.drawRect(x,y,w,h,C_FG);
  tft.drawFastHLine(x,y+min(22,h-1),w,C_MAGENTA);
  if(w>150){tft.setTextColor(C_FG,C_BG);tft.drawString(terminalNames[closing?terminalShown:target],x+5,y+5,1);}
  return true;
}
// A small compositing strip avoids visible clear/redraw flashes without
// allocating a full 320x240 framebuffer. Direct rendering is a low-memory fallback.
class ToolCanvas {
 public:
  TFT_eSprite* sprite=nullptr;
  int yOffset=0;
  void drawRect(int x,int y,int w,int h,uint16_t c){if(sprite)sprite->drawRect(x-8,y-yOffset,w,h,c);else tft.drawRect(x,y,w,h,c);}
  void fillRect(int x,int y,int w,int h,uint16_t c){if(sprite)sprite->fillRect(x-8,y-yOffset,w,h,c);else tft.fillRect(x,y,w,h,c);}
  void drawFastHLine(int x,int y,int w,uint16_t c){if(sprite)sprite->drawFastHLine(x-8,y-yOffset,w,c);else tft.drawFastHLine(x,y,w,c);}
  void drawFastVLine(int x,int y,int h,uint16_t c){if(sprite)sprite->drawFastVLine(x-8,y-yOffset,h,c);else tft.drawFastVLine(x,y,h,c);}
  void drawLine(int x,int y,int xx,int yy,uint16_t c){if(sprite)sprite->drawLine(x-8,y-yOffset,xx-8,yy-yOffset,c);else tft.drawLine(x,y,xx,yy,c);}
  void fillCircle(int x,int y,int radius,uint16_t c){if(sprite)sprite->fillCircle(x-8,y-yOffset,radius,c);else tft.fillCircle(x,y,radius,c);}
  void setTextColor(uint16_t fg,uint16_t bg){if(sprite)sprite->setTextColor(fg,bg);else tft.setTextColor(fg,bg);}
  template<class T> void drawString(const T& value,int x,int y,uint8_t font){if(sprite)sprite->drawString(value,x-8,y-yOffset,font);else tft.drawString(value,x,y,font);}
  template<class T> void drawCentreString(const T& value,int x,int y,uint8_t font){if(sprite)sprite->drawCentreString(value,x-8,y-yOffset,font);else tft.drawCentreString(value,x,y,font);}
  template<class T> void drawRightString(const T& value,int x,int y,uint8_t font){if(sprite)sprite->drawRightString(value,x-8,y-yOffset,font);else tft.drawRightString(value,x,y,font);}
};
static ToolCanvas toolCanvas;
static void toolButton(int x,int y,int w,int h,const char* name,uint16_t color){
  toolCanvas.drawRect(x,y,w,h,color);toolCanvas.setTextColor(color,C_BG);
  const uint8_t font=tft.textWidth(name,2)<=w-6?2:1;
  toolCanvas.drawCentreString(name,x+w/2,y+(h-(font==2?16:8))/2,font);
}
static uint16_t terminalAccent(uint8_t page){
  switch(page){case 1:case 2:return C_MAGENTA;case 4:case 15:return C_AMBER;case 6:return C_GREEN;case 8:case 16:return 0xB39F;case 17:return C_GREEN;default:return C_FG;}
}
static void terminalCard(int x,int y,int w,int h,const char* code,const char* name,const char* desc,uint16_t accent){
  const uint16_t panel=0x0862;
  toolCanvas.fillRect(x,y,w,h,panel);
  toolCanvas.drawRect(x,y,w,h,C_DIM);
  toolCanvas.fillRect(x,y,3,h,accent);
  toolCanvas.drawFastHLine(x+w-12,y,12,accent);
  toolCanvas.drawFastVLine(x+w-1,y,8,accent);
  toolCanvas.setTextColor(accent,panel);toolCanvas.drawString(code,x+8,y+5,1);
  toolCanvas.setTextColor(C_WHITE,panel);toolCanvas.drawString(name,x+8,y+16,2);
  toolCanvas.setTextColor(accent,panel);toolCanvas.drawString(desc,x+8,y+35,1);
}
// Sense/Net is a fictional local deck skin, never a remote connection.
static bool senseNetTool(uint8_t p){return p==2||p==3||p==4||p==5||p==8||p==9||p==11||p==13||p==15||p==16;}
// Local fictional matrix navigation. Session state only, not a network topology.
static bool matrixSession=false;
static uint16_t matrixVisited=0;
static uint32_t matrixLast=0,matrixAlert=0,matrixReports=0;
static bool matrixGps=false,matrixSd=false,matrixFault=false;
static char matrixMessage[64]="DIXIE // Ready.";
static uint32_t matrixSpeechAt=0,matrixSpeechRevision=0;
static uint8_t matrixPriority=0;
static bool matrixLinked=false,matrixLow=false;
static uint8_t matrixLines[15]={};
static bool matrixFooterPage(uint8_t p){return p==2||p==8||p==9||p==13||p==16;}
static void matrixSay(uint8_t event,uint8_t priority,uint16_t color,uint32_t now);
static uint16_t matrixMessageColor=C_FG;
static uint8_t matrixAdvisor=0;
// Original dialogue inspired by the veteran ROM construct; no book quotations.
static void matrixSay(uint8_t event,uint8_t priority,uint16_t color,uint32_t now){
  if(event>=15)return;
  if(matrixSpeechRevision && now-matrixSpeechAt<5000 && priority<matrixPriority)return;
  static const char* const lines[15][3]={
    {"What're we looking at, %s?","All right, %s. Show me the deck.","Let's see what you've got, %s."},
    {"Check the card, man.","Archive's acting up.","Damn. Storage fault."},
    {"That's peculiar. Watch the traffic.","You seeing this, %s?","Something odd in that traffic."},
    {"You're flying blind, %s.","Lost the fix, man.","No bearings. Damn."},
    {"Got your bearings back.","There's your fix.","Back on the map."},
    {"Card's gone missing.","Can't see your archive.","Where'd the card go?"},
    {"Archive's back.","Card checks out.","Got the storage back."},
    {"Other eyes are online.","Bridge checks out, %s.","Nice deck. Lot of eyes."},
    {"Lost your other eyes, man.","Bridge dropped out.","Remote link's gone quiet."},
    {"Getting cramped in here, man.","Not much room left in ROM.","Heap's running low, %s."},
    {"Some breathing room now.","Heap's looking better.","Deck's got room again."},
    {"Being dead used to be quieter.","You ever think about erasing me?","Ain't much to do in ROM."},
    {"There's your beacon.","Got a read on your gear.","Signal's in, %s."},
    {"Lost that signal, man.","Your beacon's gone quiet.","No read on that one now."},
    {"Seen that one before.","Your signal's back, %s.","There it is again, man."}
  };
  const char* line=lines[event][matrixLines[event]++%3];
  const char* op=FGDeck::operatorName();char name[19];
  snprintf(name,sizeof(name),"%.18s",op&&*op?op:"operator");
  char words[54];snprintf(words,sizeof(words),line,name);
  snprintf(matrixMessage,sizeof(matrixMessage),"DIXIE // %s",words);
  matrixMessageColor=color;matrixSpeechAt=now;matrixPriority=priority;++matrixSpeechRevision;
}
static void matrixTick(){
  if(!senseNetTool(toolPage)){matrixSession=false;return;}
  const uint32_t now=millis();
  if(matrixSession && now-matrixLast<1000)return;
  matrixLast=now;
  const auto rf=FGCore::rfView();const auto sd=FGStorage::snapshot();
  const auto db=FGAPDB::status();const auto c5=FGDualCore::status();
  const bool gps=FGGps::hasFreshFix(),fault=sd.fault||db.fault,linked=c5.verified,low=ESP.getFreeHeap()<30000;
  if(!matrixSession){
    matrixSession=true;matrixVisited=0;matrixAdvisor=0;matrixPriority=0;
    matrixSay(0,1,C_FG,now);
    if(fault)matrixSay(1,3,C_RED,now);else if(low)matrixSay(9,3,C_AMBER,now);
  }else if(fault&&!matrixFault)matrixSay(1,3,C_RED,now);
  else if(low&&!matrixLow)matrixSay(9,3,C_AMBER,now);
  else if(rf.alerts>matrixAlert)matrixSay(2,2,C_AMBER,now);
  else if(gps!=matrixGps)matrixSay(gps?4:3,2,gps?C_GREEN:C_AMBER,now);
  else if(sd.present!=matrixSd)matrixSay(sd.present?6:5,2,sd.present?C_GREEN:C_AMBER,now);
  else if(linked!=matrixLinked)matrixSay(linked?7:8,2,linked?C_GREEN:C_AMBER,now);
  else if(!low&&matrixLow)matrixSay(10,1,C_GREEN,now);
  else if(!fault&&!low&&now-matrixSpeechAt>=120000)matrixSay(11,0,C_FG,now);
  matrixAlert=rf.alerts;matrixReports=linked?c5.reports:0;
  matrixGps=gps;matrixSd=sd.present;matrixFault=fault;matrixLinked=linked;matrixLow=low;
}
static void matrixBrief(){
  const uint32_t now=millis();
  if(matrixFault)matrixSay(1,3,C_RED,now);
  else if(matrixLow)matrixSay(9,3,C_AMBER,now);
  else if(!matrixGps)matrixSay(3,2,C_AMBER,now);
  else if(!matrixLinked)matrixSay(8,2,C_AMBER,now);
  else matrixSay(11,0,C_FG,now);
}
// Local ROM animation: a new dialogue line opens a timed speaking sequence.
// The rest of the program screen retains its normal one-second update rate.
static uint8_t dixiePose(uint32_t now){
  static uint32_t last=UINT32_MAX;
  static uint32_t began=0;
  if(last!=matrixSpeechRevision){last=matrixSpeechRevision;began=now;}
  const uint32_t age=now-began;
  const bool speaking=age<min(4800UL,900UL+(unsigned long)strlen(matrixMessage)*65UL);
  return (speaking&&((age/140)%5==1||(age/140)%5==3)?1:0)
       | ((now/140)%37==12?2:0)
       | ((now/140)%41==21?4:0)
       | ((now/500)%8==3?8:0);
}
static bool dixiePixel(int i,int j,int size,uint8_t pose){
  int ax=i*GRID_DIXIE.w/size,ay=j*GRID_DIXIE.h/size;
  if((pose&8)&&ay<43)ay=max(0,ay-1);
  if((pose&1)&&ax>=25&&ax<=36&&ay>=36&&ay<=43)ay=max(0,ay-1);
  if((pose&2)&&ay>=22&&ay<=24)ax=min((int)GRID_DIXIE.w-1,ax+2);
  if((pose&4)&&ay>=20&&ay<=24&&ax>=37&&ax<=49)ay=23;
  const uint32_t bit=(uint32_t)ay*GRID_DIXIE.w+ax;
  return (pgm_read_byte(GRID_DIXIE.data+(bit>>3))&(0x80>>(bit&7)))!=0;
}
static void drawDixieBitmap(int x,int y,int size,uint8_t pose,uint16_t color){
  int first=0,last=size;
  if(toolCanvas.sprite){
    first=max(0,toolCanvas.yOffset-y);
    last=min(size,toolCanvas.yOffset+toolCanvas.sprite->height()-y);
  }
  for(int j=first;j<last;++j){
    int start=-1;
    for(int i=0;i<=size;++i){
      const bool on=i<size&&dixiePixel(i,j,size,pose);
      if(on&&start<0)start=i;
      else if(!on&&start>=0){toolCanvas.drawFastHLine(x+start,y+j,i-start,color);start=-1;}
    }
  }
}
// On an unchanged program page, update portrait scanlines only. No sprite
// allocation and no erase/paint flash. After a full compositing pass, seed
// the cache with the pixels already painted by drawDixieBitmap.
static void renderDixieMotion(uint32_t now,bool seed){
  static uint8_t previous[88][11]={};
  static uint8_t lastPage=255,lastPose=255;
  if(toolPage!=2&&toolPage!=17)return;
  const int size=toolPage==2?88:82,px=toolPage==2?13:27,py=toolPage==2?46:56;
  const uint8_t pose=dixiePose(now);
  const bool force=lastPage!=toolPage;
  if(!seed&&!force&&pose==lastPose)return;
  uint16_t row[88];
  const bool swap=tft.getSwapBytes();
  if(!seed){tft.setSwapBytes(true);tft.startWrite();}
  for(int y=0;y<size;++y){
    uint8_t packed[11]={};
    for(int x=0;x<size;++x){
      const bool on=dixiePixel(x,y,size,pose);
      if(on)packed[x>>3]|=0x80>>(x&7);
      row[x]=on?C_FG:C_BG;
    }
    if(!seed&&(force||memcmp(previous[y],packed,sizeof(packed))))
      tft.pushImage(px,py+y,size,1,row);
    memcpy(previous[y],packed,sizeof(packed));
  }
  if(!seed){tft.endWrite();tft.setSwapBytes(swap);}
  lastPage=toolPage;lastPose=pose;
}
static void matrixFooter(uint32_t now){
  (void)now;
  toolCanvas.fillRect(9,211,302,24,C_BG);
  toolCanvas.drawRect(9,211,302,24,C_FG);
  toolCanvas.drawFastHLine(10,212,300,C_MAGENTA);
  toolCanvas.setTextColor(matrixMessageColor,C_BG);
  char shortMsg[49];snprintf(shortMsg,sizeof(shortMsg),"%s",matrixMessage);
  while(shortMsg[0]&&tft.textWidth(shortMsg,1)>288)shortMsg[strlen(shortMsg)-1]=0;
  toolCanvas.drawString(shortMsg,15,221,1);
}
static void senseNetCompanion(uint32_t now){
  toolCanvas.drawRect(9,42,96,116,C_FG);
  drawDixieBitmap(13,46,88,dixiePose(now),C_FG);
  toolCanvas.drawFastHLine(10,136,94,C_MAGENTA);
  toolCanvas.setTextColor(C_GREEN,C_BG);
  toolCanvas.drawCentreString("DIXIE // ROM",57,143,1);
}
// Headerless telemetry panel: tap to cycle views; event footer pages history.
static void homeIceLine(int y,const char* key,const char* value,uint16_t color){
  toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawString(key,117,y,1);
  char text[40];snprintf(text,sizeof(text),"%s",value);
  const int room=304-117-tft.textWidth(key,1)-5;
  while(text[0]&&tft.textWidth(text,1)>room)text[strlen(text)-1]=0;
  toolCanvas.setTextColor(color,C_BG);toolCanvas.drawRightString(text,304,y,1);
}
static void homeIceDraw(uint32_t now){
  const auto rf=FGCore::rfView();const auto sd=FGStorage::snapshot();const auto node=FGDualCore::status();
  char b[48];
  toolCanvas.drawRect(111,42,199,116,C_FG);
  if(homeIceView==0){
    uint32_t rates[11]={},peak=1;
    for(unsigned i=0;i<11;++i){const auto& c=rf.channel[i];if(c.dwellMs)rates[i]=(uint64_t)c.frames*1000/c.dwellMs;peak=max(peak,rates[i]);}
    for(unsigned i=0;i<11;++i){const int x=118+i*17;const int h=(uint64_t)rates[i]*28/peak;
      if(h)toolCanvas.fillRect(x,74-h,12,h,rf.channel[i].disconnects>=20?C_AMBER:C_FG);
      snprintf(b,sizeof(b),"%u",i+1);toolCanvas.setTextColor(C_WHITE,C_BG);toolCanvas.drawCentreString(b,x+6,77,1);
    }
    snprintf(b,sizeof(b),"%lu",(unsigned long)rf.alerts);homeIceLine(91,"RF ALERTS",b,rf.alerts?C_AMBER:C_GREEN);
    homeIceLine(104,"RF",rf.paused?"PAUSED":rf.elapsedMs?"ACTIVE":"SAMPLING",rf.paused?C_AMBER:C_GREEN);
    homeIceLine(117,"GPS",owGps?"LOCKED":"NO FIX",owGps?C_GREEN:C_AMBER);
    homeIceLine(130,"ARRAY",node.verified?"VERIFIED":node.enabled?"SEARCHING":"OFF",node.verified?C_GREEN:C_AMBER);
    homeIceLine(143,"SD",owFault||sd.fault?"FAULT":sd.present?"OK":"NO SD",owFault||sd.fault?C_RED:sd.present?C_GREEN:C_AMBER);
  }else if(homeIceView==1){
    for(unsigned i=0;i<5&&i+owOffset<owCount;++i){const auto& e=owEvent(i+owOffset);
      snprintf(b,sizeof(b),"%lus",(unsigned long)((now-e.at)/1000));
      toolCanvas.setTextColor(C_DIM,C_BG);toolCanvas.drawString(b,117,47+i*19,1);
      snprintf(b,sizeof(b),"%s",e.message);while(b[0]&&tft.textWidth(b,1)>143)b[strlen(b)-1]=0;
      toolCanvas.setTextColor(e.color,C_BG);toolCanvas.drawString(b,160,47+i*19,1);
    }
    if(!owCount){toolCanvas.setTextColor(C_DIM,C_BG);toolCanvas.drawString("NO EVENTS",117,47,1);}
    snprintf(b,sizeof(b),"%u/%u  TAP: OLDER",owCount?owOffset/5+1:0,(owCount+4)/5);
    toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawString(b,117,145,1);
  }else{
    homeIceLine(47,"RF",owRadio?"ONLINE":"PAUSED",owRadio?C_GREEN:C_AMBER);
    homeIceLine(63,"SD",owFault||sd.fault?"FAULT":sd.present?"OK":"NO SD",owFault||sd.fault?C_RED:sd.present?C_GREEN:C_AMBER);
    snprintf(b,sizeof(b),"%lu B",(unsigned long)ESP.getFreeHeap());homeIceLine(79,"HEAP",b,owLow?C_AMBER:C_GREEN);
    snprintf(b,sizeof(b),"%lu",(unsigned long)state.dropped);homeIceLine(95,"RF DROPS",b,C_AMBER);
    homeIceLine(111,"GPS",owGps?"LOCKED":"NO FIX",owGps?C_GREEN:C_AMBER);
    homeIceLine(127,"ARRAY",node.verified?"VERIFIED":"UNVERIFIED",node.verified?C_GREEN:C_AMBER);
    homeIceLine(143,"MODE","PASSIVE",C_FG);
  }
}
static void senseNetGlyph(int x,int y,uint8_t i,uint16_t c){
  if(i==0){
    toolCanvas.drawLine(x+16,y,x+29,y+5,c);toolCanvas.drawLine(x+29,y+5,x+27,y+17,c);
    toolCanvas.drawLine(x+27,y+17,x+16,y+27,c);toolCanvas.drawLine(x+16,y+27,x+5,y+17,c);
    toolCanvas.drawLine(x+5,y+17,x+3,y+5,c);toolCanvas.drawLine(x+3,y+5,x+16,y,c);
    toolCanvas.drawFastVLine(x+16,y+7,10,c);toolCanvas.fillCircle(x+16,y+21,1,c);
  }else if(i==1){
    const int pts[][2]={{0,14},{5,14},{9,6},{14,23},{19,1},{24,19},{28,14},{31,14}};
    for(unsigned j=1;j<sizeof(pts)/sizeof(pts[0]);++j)toolCanvas.drawLine(x+pts[j-1][0],y+pts[j-1][1],x+pts[j][0],y+pts[j][1],c);
  }else if(i==2){
    toolCanvas.drawLine(x+16,y+5,x+5,y+22,c);toolCanvas.drawLine(x+16,y+5,x+27,y+22,c);toolCanvas.drawFastHLine(x+5,y+22,22,c);
    toolCanvas.fillCircle(x+16,y+5,4,c);toolCanvas.fillCircle(x+5,y+22,4,c);toolCanvas.fillCircle(x+27,y+22,4,c);
  }else{
    toolCanvas.drawFastVLine(x+16,y,28,c);toolCanvas.drawLine(x+16,y,x+25,y+7,c);
    toolCanvas.drawLine(x+25,y+7,x+7,y+22,c);toolCanvas.drawLine(x+7,y+6,x+25,y+21,c);
    toolCanvas.drawLine(x+25,y+21,x+16,y+27,c);
  }
}
// Four direct-access utility programs, 2x2.
static constexpr int menuX=111,menuY=42,menuStepX=101,menuStepY=84,menuW=98,menuH=78;
static void senseNetSector(int x,int y,uint8_t i,const char* name,uint16_t color){
  toolCanvas.fillRect(x,y,menuW,menuH,C_BG);
  toolCanvas.drawRect(x,y,menuW,menuH,C_FG);
  toolCanvas.drawFastHLine(x+4,y+47,menuW-8,C_MAGENTA);
  senseNetGlyph(x+(menuW-32)/2,y+10,i,color);
  const uint8_t font=tft.textWidth(name,2)<=menuW-8?2:1;
  toolCanvas.setTextColor(C_GREEN,C_BG);
  toolCanvas.drawCentreString(name,x+menuW/2,y+55,font);
}
// ROM construct: original low-resolution CRT portrait; no bitmap or heap allocation.
static uint8_t dixieTopic=0;
static void dixiePortrait(uint32_t now){
  const int x=12,y=43;
  toolCanvas.fillRect(x,y,112,106,C_BG);
  toolCanvas.drawRect(x,y,112,106,C_FG);
  drawDixieBitmap(x+15,y+13,82,dixiePose(now),C_FG);
  toolCanvas.setTextColor(C_GREEN,C_BG);toolCanvas.drawString("ROM // 01",x+4,y+3,1);
  toolCanvas.drawRightString("READ ONLY",x+108,y+96,1);
}
static void dixieRow(int y,const char* label,const char* value,uint16_t color){
  toolCanvas.setTextColor(C_WHITE,C_BG);toolCanvas.drawString(label,133,y,1);
  toolCanvas.setTextColor(color,C_BG);toolCanvas.drawRightString(value,306,y,1);
}
static void dixieConsole(bool full,uint32_t now){
  const auto rf=FGCore::rfView();
  const auto sd=FGStorage::snapshot();
  const auto db=FGAPDB::status();
  const auto c5=FGDualCore::status();
  const bool gps=FGGps::hasFreshFix(),radio=state.running&&!rf.paused;
  const bool fault=sd.fault||db.fault;
  const char* speech="";
  char b[32];
  if(full)dixiePortrait(now);
  toolCanvas.setTextColor(C_GREEN,C_BG);toolCanvas.drawString("McCOY PAULEY",133,45,2);
  toolCanvas.setTextColor(C_DIM,C_BG);toolCanvas.drawString("DIXIE FLATLINE / LOCAL ROM",133,65,1);
  switch(dixieTopic){
    case 0:
      dixieRow(82,"RADIO",radio?"PASSIVE":"PAUSED",radio?C_GREEN:C_AMBER);
      dixieRow(96,"GPS",gps?"FIX":"NO FIX",gps?C_GREEN:C_AMBER);
      dixieRow(110,"ARCHIVE",fault?"FAULT":sd.present?"READY":"NO SD",fault?C_RED:sd.present?C_GREEN:C_AMBER);
      dixieRow(124,"C5",c5.verified?"VERIFIED":c5.enabled?"SEARCHING":"OFF",c5.verified?C_GREEN:C_AMBER);
      speech=fault?"Archive's hurting. Check the card.":!radio?"Radio's quiet. Deck is paused.":!gps?"No satellite fix, cowboy.":"Deck looks alive, cowboy.";
      break;
    case 1:
      dixieRow(82,"RADIO",radio?"PASSIVE":"PAUSED",radio?C_GREEN:C_AMBER);
      snprintf(b,sizeof(b),"%u",state.activeAPs);dixieRow(96,"LIVE APs",b,C_FG);
      snprintf(b,sizeof(b),"%u",state.channel);dixieRow(110,"CHANNEL",b,C_FG);
      snprintf(b,sizeof(b),"%lu",(unsigned long)rf.alerts);dixieRow(124,"RF ALERTS",b,rf.alerts?C_AMBER:C_FG);
      speech=!radio?"No fresh traffic while paused.":rf.alerts?"ICE chatter noted. Not proof of attack.":"Listening, not touching the matrix.";
      break;
    case 2:
      dixieRow(82,"GPS",gps?"FIX":"NO FIX",gps?C_GREEN:C_AMBER);
      dixieRow(96,"SD",sd.present?"PRESENT":"MISSING",sd.present?C_GREEN:C_AMBER);
      dixieRow(110,"DB",fault?"FAULT":"NO FAULT",fault?C_RED:C_GREEN);
      snprintf(b,sizeof(b),"%lu",(unsigned long)db.uniqueCommitted);dixieRow(124,"SAVED APs",b,C_FG);
      speech=fault?"Archive fault. Inspect storage.":!sd.present?"Can't read a card that isn't here.":"Archive is read-only in this mode.";
      break;
    default:
      dixieRow(82,"C5",c5.verified?"VERIFIED":c5.enabled?"SEARCHING":"OFF",c5.verified?C_GREEN:C_AMBER);
      snprintf(b,sizeof(b),"%u",c5.ap24);dixieRow(96,"2.4 GHz",c5.scanOk?b:"--",C_FG);
      snprintf(b,sizeof(b),"%u",c5.ap5);dixieRow(110,"5 GHz",c5.scanOk&&c5.dualBand?b:"--",C_FG);
      snprintf(b,sizeof(b),"%lu",(unsigned long)c5.reports);dixieRow(124,"REPORTS",b,C_FG);
      speech=c5.scanOk?"Remote survey is in.":c5.verified?"Verified. Waiting on a valid survey.":c5.enabled?"No verified report yet.":"Remote core is off. Use DUAL CORE.";
      break;
  }
  toolCanvas.drawRect(12,155,296,40,C_DIM);
  toolCanvas.setTextColor(C_GREEN,C_BG);toolCanvas.drawString("DIXIE >",17,160,1);
  toolCanvas.setTextColor(C_WHITE,C_BG);toolCanvas.drawString(speech,17,176,1);
  const char* names[]={"DECK","RF","ARCHIVE","C5"};
  for(int i=0;i<4;++i)toolButton(12+i*75,209,71,24,names[i],dixieTopic==i?C_GREEN:C_DIM);
}
static void toolLine(int y,const char* key,const char* value,uint16_t color=C_FG){
  const uint8_t font=tft.textWidth(key,2)+tft.textWidth(value,2)+12<=295?2:1;
  toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawString(key,12,y,font);
  toolCanvas.setTextColor(color==C_FG?C_GREEN:color,C_BG);toolCanvas.drawRightString(value,307,y,font);
  toolCanvas.drawFastHLine(12,y+16,296,0x032A);
}
static void toolNumber(int y,const char* key,uint32_t n,uint16_t color=C_FG){
  char b[20];snprintf(b,sizeof(b),"%lu",(unsigned long)n);toolLine(y,key,b,color);
}
// Fixed footer; page navigation never changes the active subsystem.
static uint8_t detailPages(uint8_t p){return p==3?4:p==4?3:p>=5&&p<=8?2:1;}
static void detailFooter(){
  const uint8_t total=detailPages(toolPage);
  toolCanvas.drawFastHLine(12,207,296,C_MAGENTA);
  if(total>1){
    toolCanvas.setTextColor(C_FG,C_BG);
    toolCanvas.drawCentreString("<",42,213,2);
    toolCanvas.drawCentreString(">",278,213,2);
    for(uint8_t i=0;i<total;++i)toolCanvas.fillCircle(160-(total-1)*7+i*14,222,3,i==detailPage?C_GREEN:0x032A);
  }
}
static void detailRows(){
  const auto rf=FGCore::rfView();
  char b[48];
  if(toolPage==3){
    const unsigned first=(detailPage-1)*4;
    toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawString("CH   FPS    BCN    PROBE   DISC",12,44,1);
    for(unsigned i=first;i<11 && i<first+4;++i){
      const auto& c=rf.channel[i];const int y=66+(i-first)*29;
      if(c.dwellMs)snprintf(b,sizeof(b),"%02u  %5lu  %5lu  %5lu  %5lu",i+1,(unsigned long)((uint64_t)c.frames*1000/c.dwellMs),(unsigned long)c.beacons,(unsigned long)c.probes,(unsigned long)c.disconnects);
      else snprintf(b,sizeof(b),"%02u  -- NOT SAMPLED --",i+1);
      toolCanvas.setTextColor(C_WHITE,C_BG);toolCanvas.drawString(b,12,y,1);
      if(c.frames)snprintf(b,sizeof(b),"   RSSI %ld dBm / DWELL %lu ms",(long)(c.rssiSum/(int32_t)c.frames),(unsigned long)c.dwellMs);
      else snprintf(b,sizeof(b),"   RSSI -- / DWELL %lu ms",(unsigned long)c.dwellMs);
      toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawString(b,12,y+13,1);
    }
    toolNumber(188,"WINDOW (ms)",rf.elapsedMs);
  }else if(toolPage==4){
    if(detailPage==1){
      for(int i=0;i<6;++i){snprintf(b,sizeof(b),"CH %02d DISCONNECTS",i+1);toolNumber(44+i*24,b,rf.channel[i].disconnects);}
    }else{
      for(int i=6;i<11;++i){snprintf(b,sizeof(b),"CH %02d DISCONNECTS",i+1);toolNumber(44+(i-6)*24,b,rf.channel[i].disconnects);}
      toolLine(170,"THRESHOLD","20 / min 100ms dwell");
      if(rf.alerts)toolNumber(188,"LAST ALERT (s AGO)",(millis()-rf.lastAlertMs)/1000);else toolLine(188,"LAST ALERT","NONE");
    }
  }else if(toolPage==5){
    toolNumber(44,"CURRENT CHANNEL",state.channel);
    toolNumber(68,"HOP (ms)",FGCore::hopInterval());
    toolNumber(92,"BEACONS",state.beacons);
    toolNumber(116,"PROBE RESPONSES",state.probeResponses);
    toolNumber(140,"DATA FRAMES",state.dataFrames);
    toolNumber(164,"DISCOVERIES",state.discoveries);
    toolLine(188,"RADIO",FGCore::hopPaused()?"PAUSED":"MONITORING");
  }else if(toolPage==6){
    const auto gps=FGGps::snapshot();const bool fresh=FGGps::hasFreshFix();
    snprintf(b,sizeof(b),"%.6f",gps.latitude);toolLine(44,"LATITUDE",fresh?b:"--");
    snprintf(b,sizeof(b),"%.6f",gps.longitude);toolLine(68,"LONGITUDE",fresh?b:"--");
    snprintf(b,sizeof(b),"%.1f m",gps.altitudeM);toolLine(92,"ALTITUDE",fresh&&gps.altitudeValid&&millis()-gps.lastGgaMs<=5000?b:"--");
    toolLine(116,"UTC",fresh?gps.utc:"--");
    if(gps.lastRmcMs)toolNumber(140,"LAST VALID FIX (ms)",millis()-gps.lastRmcMs);else toolLine(140,"LAST VALID FIX","NONE");
    toolLine(164,"FIX",fresh?"FRESH":"UNAVAILABLE",fresh?C_GREEN:C_AMBER);
    toolLine(188,"UART","9600 / GPIO35");
  }else if(toolPage==7){
    const auto db=FGAPDB::status();
    toolNumber(44,"RECORDS",db.recordsCommitted);toolNumber(68,"NEW THIS BOOT",db.newThisBoot);
    toolNumber(92,"OPEN NEW",db.openNewThisBoot);toolNumber(116,"IO ERRORS",db.ioErrors);
    toolNumber(140,"QUEUE DROPS",db.queueDrops);toolNumber(164,"INTEL DROPS",db.intelDrops);
    toolLine(188,"DATABASE",db.fault?"FAULT":"NO FAULT REPORTED",db.fault?C_RED:C_FG);
  }else if(toolPage==8){
    const auto link=FGDualCore::status();
    const auto a=FGDualCore::arrayStatus();
    if(a.verified){snprintf(b,sizeof(b),"%016llX",(unsigned long long)a.bridge);toolLine(43,"BRIDGE ID",b);}
    else toolLine(43,"BRIDGE ID","--");
    const char* names[]={"IDLE WORKER","2.4G WORKER","5G WORKER","BLE WORKER"};
    for(unsigned i=0;i<3;++i){const auto& s=a.slots[i];if(a.verified&&i<a.shown){snprintf(b,sizeof(b),"%016llX",(unsigned long long)s.owner);toolLine(62+i*19,names[s.role&3],b);}else toolLine(62+i*19,"WORKER",a.verified?"VACANT":"--");}
    toolNumber(119,"SIGNED POLLS",link.reports);toolNumber(138,"FREE HEAP (B)",ESP.getFreeHeap());
    toolLine(157,"LINK MODE","AUTH GATT POLL");
  }
}
// P4C.2: short-lived view of authenticated BLE snapshots, never a tracking log.
// P5.2F: LIVE is the deduplicated union of every fresh BLE worker snapshot.
static FGGhostLive::Union ghostLive;
static uint32_t ghostLiveAt=0;            // when ghostLive was built
static uint64_t ghostPageBridge=0,ghostPageSession=0;
static FGGhostView::Record ghostRows[4],ghostSelected;
static uint8_t ghostRowCount=0;
static uint16_t ghostOffset=0;
static uint32_t ghostPaintMs=0;
static bool ghostDetail=false;
static FGGhostEnroll::Key ghostOwned[FGGhostEnroll::Capacity]{};
static FGGhostEnroll::Key ghostPending{};
static size_t ghostOwnedCount=0,ghostWatchOffset=0;
static bool ghostOwnedOK=false;
static uint8_t ghostConfirm=0; // 1 enroll, 2 remove
static const char* ghostNotice=nullptr;
static FGGhostEnroll::Key ghostKey(const FGGhostView::Record& r){FGGhostEnroll::Key k{};memcpy(k.bytes,r.address,6);k.bytes[6]=r.type;return k;}
static FGGhostSession::Session ghostHistory;
static bool ghostHistoryActive=false,ghostWatchDetail=false;
static FGGhostEnroll::Key ghostWatchKey{};
static size_t ghostEventOffset=0;
static uint32_t ghostHistoryPoll=0,ghostSpokeAt=0;
// Cached BLE snapshots (any age) into all[]; fresh usable ones of one bridge
// session into use[]. Returns the usable count.
static unsigned ghostSources(FGGhostSession::Snapshot (&use)[FGGhostSession::Sources],unsigned* cached=nullptr){
  GridCydRecords::Snapshot all[GridIngest::CydCache::Buffers];
  const unsigned n=FGArrayRecords::entries(4,all,GridIngest::CydCache::Buffers);
  if(cached)*cached=n;
  return FGGhostSession::select(all,n,use);
}
static bool ghostRead(const GridCydRecords::Snapshot& s,uint16_t i,uint8_t (&raw)[FGArrayRecords::RecordBytes]){return FGArrayRecords::entryRecord(s,i,raw);}
static bool ghostCurrent(const GridCydRecords::Snapshot& s){
  GridCydRecords::Snapshot all[GridIngest::CydCache::Buffers];
  const unsigned n=FGArrayRecords::entries(4,all,GridIngest::CydCache::Buffers);
  for(unsigned i=0;i<n;++i)if(GridCydRecords::same(all[i],s))return true;
  return false;
}
static void ghostSyncOwned(){
  if(!ghostOwnedOK){ghostHistory.reset();ghostEventOffset=0;return;}
  FGGhostSession::Snapshot use[FGGhostSession::Sources];const unsigned n=ghostSources(use);
  if(ghostHistory.configure(ghostOwned,ghostOwnedCount,use,n))ghostEventOffset=0;
}
static void ghostLoadOwned(){ghostOwnedOK=FGRunIntel::readOwned(ghostOwned,ghostOwnedCount);ghostWatchOffset=0;ghostNotice=nullptr;ghostSyncOwned();ghostHistoryActive=true;}
static void ghostHistoryTick(){
  if(!matrixFooterPage(toolPage)){
    if(ghostHistoryActive){ghostHistory.reset();ghostHistoryActive=false;ghostEventOffset=0;ghostSpokeAt=0;}
    return;
  }
  if(!ghostHistoryActive||!ghostOwnedOK||!ghostHistory.count())return;
  const uint32_t now=millis();if(now-ghostHistoryPoll<500)return;ghostHistoryPoll=now;
  // One merged round over every fresh BLE worker (design note D4).
  FGGhostSession::Snapshot use[FGGhostSession::Sources];unsigned cached=0;const unsigned n=ghostSources(use,&cached);
  if(!cached){ghostHistory.unavailable();return;}
  if(!ghostHistory.pending(use,n))return;
  const auto event=ghostHistory.ingest(use,n,now,ghostRead,ghostCurrent);
  if(ghostEventOffset>=ghostHistory.eventCount())ghostEventOffset=0;
  if(event){
    Serial.printf("[GHOST HISTORY] event=%u enrolled=%u events=%u\n",(unsigned)event,(unsigned)ghostHistory.count(),(unsigned)ghostHistory.eventCount());
    if(!ghostSpokeAt||now-ghostSpokeAt>=30000){matrixSay(11+event,1,0xB39F,now);ghostSpokeAt=now;}
  }
}
static const char* ghostEventLabel(uint8_t kind){return kind==FGGhostSession::First?"FIRST SEEN":kind==FGGhostSession::Returned?"REAPPEARED":"NOT SEEN";}
static uint16_t ghostPresenceColor(const char* p){return !strcmp(p,"SEEN")?C_GREEN:!strcmp(p,"NOT SEEN")?C_AMBER:C_DIM;}
static void ghostAge(uint32_t now,uint32_t then,char* out,size_t n){const uint32_t sec=(now-then)/1000;if(sec<60)snprintf(out,n,"%lus ago",(unsigned long)sec);else if(sec<3600)snprintf(out,n,"%lum ago",(unsigned long)(sec/60));else snprintf(out,n,"%luh ago",(unsigned long)(sec/3600));}
static void ghostClearView(){
  ghostConfirm=0;ghostNotice=nullptr;ghostWatchDetail=false;ghostEventOffset=0;
  ghostLive.clear();ghostRowCount=0;ghostOffset=0;ghostDetail=false;ghostSelected=FGGhostView::Record{};
  for(auto& r:ghostRows)r=FGGhostView::Record{};
}
static bool ghostDetailCurrent(const FGGhostSession::Snapshot* use,unsigned n,uint32_t now){
  return ghostLive.sameSession(use,n)&&ghostLive.ageMs+(uint32_t)(now-ghostLiveAt)<=60000;
}
static void ghostPrepare(uint32_t now){
  FGGhostSession::Snapshot use[FGGhostSession::Sources];const unsigned n=ghostSources(use);
  if(ghostDetail){
    if(ghostDetailCurrent(use,n,now))return;
    ghostClearView();
  }
  if(!n){ghostClearView();return;}
  // Keep the page across new surveys of the same bridge session.
  if(use[0].bridge!=ghostPageBridge||use[0].session!=ghostPageSession){ghostOffset=0;ghostPageBridge=use[0].bridge;ghostPageSession=use[0].session;}
  // Rebuild the union only when the source set or a survey changes.
  if(!ghostLive.same(use,n)){
    if(!ghostLive.build(use,n,ghostRead)){ghostRowCount=0;return;} // retried next frame
    ghostLiveAt=now;
  }
  const uint16_t count=ghostLive.count;
  if(ghostOffset>=count)ghostOffset=count?((count-1)/4)*4:0;
  ghostPaintMs=now;ghostRowCount=0;
  for(auto& r:ghostRows)r=FGGhostView::Record{};
  for(unsigned i=0;i<4&&ghostOffset+i<count;++i){
    uint8_t raw[FGArrayRecords::RecordBytes];
    if(!ghostLive.row(ghostOffset+i,ghostRead,raw)||!FGGhostView::decode(raw,ghostRows[i])){
      ghostLive.clear();ghostRowCount=0;return;
    }
    ++ghostRowCount;
  }
}
static void ghostTap(int16_t x,int16_t y){
  if(ghostConfirm){
    if(y>=181&&y<206&&x>=12&&x<308){
      if(x>=164){
        const bool ok=FGRunIntel::changeOwned(ghostPending,ghostConfirm==1,ghostOwned,ghostOwnedCount);
        ghostNotice=ok?"WATCHLIST SAVED":"SD / ENROLLMENT ERROR";
        ghostOwnedOK=ok;ghostSyncOwned();if(ghostConfirm==2)ghostWatchDetail=false;if(ghostWatchOffset>=ghostOwnedCount)ghostWatchOffset=0;
      }
      ghostConfirm=0;
    }
    return;
  }
  if(ghostView==1){
    if(ghostWatchDetail){
      if(y>=181&&y<206&&x>=12&&x<308){
        if(x<156)ghostWatchDetail=false;
        else if(x>=164&&ghostOwnedOK){ghostPending=ghostWatchKey;ghostConfirm=2;}
      }return;
    }
    if(y>=181&&y<206){if(x<86&&ghostWatchOffset>=4)ghostWatchOffset-=4;else if(x>=234&&ghostWatchOffset+4<ghostOwnedCount)ghostWatchOffset+=4;}
    else if(ghostOwnedOK&&x>=12&&x<308&&y>=55&&y<175&&(y-55)%30<27){const size_t i=ghostWatchOffset+(y-55)/30;if(i<ghostOwnedCount){ghostWatchKey=ghostOwned[i];ghostWatchDetail=true;}}
    return;
  }
  if(ghostView==2){
    if(y>=181&&y<206){if(x<86&&ghostEventOffset>=5)ghostEventOffset-=5;else if(x>=234&&ghostEventOffset+5<ghostHistory.eventCount())ghostEventOffset+=5;}return;
  }
  if(ghostView!=0)return;
  if(ghostDetail){
    if(y>=181&&y<206&&x>=12&&x<308){
      if(x<156)ghostDetail=false;
      else if(x>=164&&ghostOwnedOK){const auto k=ghostKey(ghostSelected);if(FGGhostEnroll::eligible(k)&&FGGhostEnroll::index(ghostOwned,ghostOwnedCount,k)<0&&ghostOwnedCount<FGGhostEnroll::Capacity){ghostPending=k;ghostConfirm=1;}}
    }return;
  }
  if(y>=181&&y<206){
    if(x>=12&&x<86&&ghostOffset>=4)ghostOffset-=4;
    else if(x>=234&&x<308&&ghostOffset+4<ghostLive.count)ghostOffset+=4;
    return;
  }
  if(x>=12&&x<308&&y>=55&&y<175){
    const unsigned i=(y-55)/30;
    if(i<ghostRowCount&&(y-55)%30<27){
      FGGhostSession::Snapshot use[FGGhostSession::Sources];const unsigned n=ghostSources(use);
      if(ghostDetailCurrent(use,n,millis())){ghostSelected=ghostRows[i];ghostDetail=true;}
    }
  }
}
static void ghostDraw(uint32_t now){
  constexpr uint16_t purple=0xB39F;
  if(ghostConfirm){
    char line[20];FGGhostEnroll::line(ghostPending,line);
    toolCanvas.setTextColor(purple,C_BG);toolCanvas.drawCentreString(ghostConfirm==1?"ENROLL OWN EQUIPMENT?":"REMOVE ENROLLMENT?",160,61,2);
    toolCanvas.drawCentreString(line,160,96,2);
    toolCanvas.setTextColor(C_AMBER,C_BG);
    toolCanvas.drawCentreString(ghostConfirm==1?"Confirm this is your authorized test device.":"Future enrolled observations will stop.",160,132,1);
    toolButton(12,181,144,24,"CANCEL",C_FG);toolButton(164,181,144,24,"CONFIRM",purple);return;
  }
  if(ghostView==1){
    char b[64];snprintf(b,sizeof(b),"ENROLLED %u / 16",(unsigned)ghostOwnedCount);toolCanvas.setTextColor(purple,C_BG);toolCanvas.drawString(b,12,43,1);
    if(!ghostOwnedOK){toolLine(90,"ENROLLMENT","SD READ / WRITE ERROR",C_AMBER);return;}
    if(ghostWatchDetail){
      const int i=ghostHistory.index(ghostWatchKey);char addr[20];FGGhostEnroll::line(ghostWatchKey,addr);addr[17]=0;
      toolLine(53,"ADDRESS",addr,purple);
      if(i>=0){const auto& d=ghostHistory.device(i);const char* status=ghostHistory.presence(i);
        toolLine(71,"OBSERVATION",status,ghostPresenceColor(status));
        if(d.seen){ghostAge(now,d.firstMs,b,sizeof(b));toolLine(89,"FIRST SEEN",b);ghostAge(now,d.lastMs,b,sizeof(b));toolLine(107,"LAST SEEN",b);
          snprintf(b,sizeof(b),"%d / %d dBm",(int)d.latest.rssi,(int)d.peak);toolLine(125,"RSSI / PEAK",b,purple);
          snprintf(b,sizeof(b),"%.1f dBm",d.meanQ8/256.0);toolLine(143,"SMOOTHED RSSI",b,purple);
          snprintf(b,sizeof(b),"%lu / %lu",(unsigned long)d.surveys,(unsigned long)d.returns);toolLine(161,"SURVEYS / RETURNS",b,purple);
        }else toolLine(107,"HISTORY","WAITING FOR NEW SURVEY",C_DIM);
      }else toolLine(89,"ADDRESS TYPE","UNSUPPORTED FOR HISTORY",C_AMBER);
      toolButton(12,181,144,24,"BACK",purple);toolButton(164,181,144,24,"REMOVE",C_RED);return;
    }
    for(size_t j=0;j<4&&ghostWatchOffset+j<ghostOwnedCount;++j){const auto& k=ghostOwned[ghostWatchOffset+j];const int i=ghostHistory.index(k);char addr[20];FGGhostEnroll::line(k,addr);addr[17]=0;const int y=55+j*30;
      const auto* d=i>=0?&ghostHistory.device(i):nullptr;const char* status=i>=0?ghostHistory.presence(i):"UNSUPPORTED ID";
      toolCanvas.drawRect(12,y,296,27,C_DIM);toolCanvas.setTextColor(purple,C_BG);toolCanvas.drawString(addr,17,y+2,2);
      if(d&&d->seen){snprintf(b,sizeof(b),"%d dBm",(int)d->latest.rssi);toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawRightString(b,302,y+5,1);}
      snprintf(b,sizeof(b),"%s / RETURNS %lu",status,(unsigned long)(d?d->returns:0));toolCanvas.setTextColor(ghostPresenceColor(status),C_BG);toolCanvas.drawString(b,17,y+18,1);
    }
    if(!ghostOwnedCount)toolLine(90,"WATCHLIST","EMPTY - ADD VIA LIVE",C_DIM);
    toolButton(12,181,74,24,"PREV",ghostWatchOffset?purple:C_DIM);toolButton(234,181,74,24,"NEXT",ghostWatchOffset+4<ghostOwnedCount?purple:C_DIM);
    if(ghostNotice){toolCanvas.setTextColor(purple,C_BG);toolCanvas.drawCentreString(ghostNotice,160,188,1);}return;
  }
  if(ghostView==2){
    const size_t count=ghostHistory.eventCount();char b[40];snprintf(b,sizeof(b),"SESSION EVENTS / %u",(unsigned)count);toolCanvas.setTextColor(purple,C_BG);toolCanvas.drawString(b,12,43,1);
    if(!count)toolLine(90,"EVENTS",ghostOwnedOK?"NO OBSERVED EVENTS":"SD ERROR",C_DIM);
    for(size_t j=0;j<5&&ghostEventOffset+j<count;++j){const auto& e=ghostHistory.event(ghostEventOffset+j);if(e.slot>=ghostHistory.count())continue;const int y=55+j*24;char addr[20];FGGhostEnroll::line(ghostHistory.key(e.slot),addr);addr[17]=0;
      toolCanvas.setTextColor(e.kind==FGGhostSession::Missed?C_AMBER:purple,C_BG);toolCanvas.drawString(ghostEventLabel(e.kind),12,y,1);ghostAge(now,e.at,b,sizeof(b));toolCanvas.drawRightString(b,307,y,1);
      toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawString(addr,12,y+10,1);
    }
    toolButton(12,181,74,24,"PREV",ghostEventOffset?purple:C_DIM);toolButton(234,181,74,24,"NEXT",ghostEventOffset+5<count?purple:C_DIM);return;
  }
  if(ghostView!=0){
    toolCanvas.setTextColor(purple,C_BG);
    toolCanvas.drawString(ghostView==1?"ENROLLED EQUIPMENT":"DEVICE EVENT HISTORY",12,47,2);
    toolCanvas.setTextColor(C_AMBER,C_BG);
    toolCanvas.drawCentreString("HISTORY ENGINE PENDING",160,103,2);
    toolCanvas.setTextColor(C_DIM,C_BG);
    toolCanvas.drawCentreString("Live observations remain available.",160,130,1);
    toolCanvas.drawCentreString("Tap header to select LIVE.",160,147,1);
    return;
  }
  char b[64];
  if(!ghostLive.valid){
    toolLine(46,"ARRAY BLE",FGDualCore::autoEnabled()?"WAITING FOR SURVEY":"ARRAY OFF",C_AMBER);
    toolCanvas.setTextColor(C_DIM,C_BG);toolCanvas.drawString("No fresh authenticated BLE snapshot.",12,90,1);
    toolCanvas.drawString("Enable array link in NET INTEL.",12,107,1);return;
  }
  const unsigned age=(ghostLive.ageMs+(uint32_t)(now-ghostLiveAt))/1000;
  if(ghostDetail){
    const auto& r=ghostSelected;
    snprintf(b,sizeof(b),"SAMPLE AGE %us%s",age,ghostLive.partial()?" / PARTIAL":"");
    toolCanvas.setTextColor(C_AMBER,C_BG);toolCanvas.drawString(b,12,43,1);
    toolLine(53,"NAME",r.name[0]?r.name:"UNNAMED",purple);
    char addr[18];FGGhostView::addressText(r,addr);toolLine(70,"ADDRESS",addr,purple);
    toolLine(87,"ADDR TYPE",FGGhostView::addressType(r.type));
    snprintf(b,sizeof(b),"%d dBm",(int)r.rssi);toolLine(104,"SAMPLED RSSI",b);
    const char* company=(r.flags&1)?FGGhostLabels::company(r.company):nullptr;
    if(company)snprintf(b,sizeof(b),"%s / %04X",company,(unsigned)r.company);
    else if(r.flags&1)snprintf(b,sizeof(b),"0x%04X / UNKNOWN",(unsigned)r.company);
    else snprintf(b,sizeof(b),"NOT ADVERTISED");
    toolLine(121,"ADV COMPANY",b,purple);
    uint16_t id=0;
    if(FGGhostView::standardService(r,id)){snprintf(b,sizeof(b),"0x%04X",(unsigned)id);toolLine(138,"SERVICE UUID",b,purple);toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawString(FGGhostView::serviceLabel(id),12,155,1);}
    else if(r.flags&2){char uuid[37];FGGhostView::uuidText(r,uuid);toolLine(138,"SERVICE UUID","128-BIT",purple);toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawString(uuid,12,155,1);}
    else toolLine(138,"SERVICE UUID","NOT ADVERTISED",C_DIM);
    toolCanvas.setTextColor(C_DIM,C_BG);toolCanvas.drawString("Advertised metadata, not verified identity.",12,169,1);
    const auto k=ghostKey(r);const bool enrolled=FGGhostEnroll::index(ghostOwned,ghostOwnedCount,k)>=0;
    const bool canAdd=ghostOwnedOK&&!enrolled&&FGGhostEnroll::eligible(k)&&ghostOwnedCount<FGGhostEnroll::Capacity;
    toolButton(12,181,144,24,"BACK",purple);toolButton(164,181,144,24,!ghostOwnedOK?"SD ERROR":enrolled?"ENROLLED":!FGGhostEnroll::eligible(k)?"ROTATING ID":ghostOwnedCount>=FGGhostEnroll::Capacity?"LIST FULL":"ADD TO WATCHLIST",canAdd?purple:C_DIM);return;
  }
  if(ghostLive.sources>1)snprintf(b,sizeof(b),"ARRAY BLE x%u / %us%s",ghostLive.sources,age,ghostLive.partial()?" / PARTIAL":"");
  else snprintf(b,sizeof(b),"ARRAY BLE / %us%s",age,ghostLive.partial()?" / PARTIAL":"");
  toolCanvas.setTextColor(ghostLive.partial()?C_AMBER:purple,C_BG);toolCanvas.drawString(b,12,43,1);
  for(unsigned i=0;i<ghostRowCount;++i){
    const auto& r=ghostRows[i];const int y=55+i*30;
    toolCanvas.drawRect(12,y,296,27,C_DIM);
    // Keep the name clear of the right-aligned RSSI, including long names.
    char name[25];snprintf(name,sizeof(name),"%.24s",r.name[0]?r.name:"UNNAMED BLE");
    while(name[0]&&tft.textWidth(name,2)>210)name[strlen(name)-1]=0;
    toolCanvas.setTextColor(purple,C_BG);toolCanvas.drawString(name,17,y+2,2);
    snprintf(b,sizeof(b),"%d dBm",(int)r.rssi);toolCanvas.setTextColor(C_GREEN,C_BG);toolCanvas.drawRightString(b,302,y+5,1);
    uint16_t id=0;
    const bool standard=FGGhostView::standardService(r,id);
    const char* cap=standard?FGGhostLabels::capability(id):nullptr;
    const char* company=(r.flags&1)?FGGhostLabels::company(r.company):nullptr;
    if(cap&&company)snprintf(b,sizeof(b),"%s / %s",company,cap);
    else if(cap)snprintf(b,sizeof(b),"%s / %s",FGGhostView::addressType(r.type),cap);
    else if(company)snprintf(b,sizeof(b),"%s / %s",FGGhostView::addressType(r.type),company);
    else if(r.flags&1)snprintf(b,sizeof(b),"%s / CID %04X",FGGhostView::addressType(r.type),(unsigned)r.company);
    else if(standard)snprintf(b,sizeof(b),"%s / UUID %04X",FGGhostView::addressType(r.type),(unsigned)id);
    else snprintf(b,sizeof(b),"%s / %s",FGGhostView::addressType(r.type),(r.flags&2)?"128-BIT UUID":"NO SERVICE ID");
    while(b[0]&&tft.textWidth(b,1)>284)b[strlen(b)-1]=0;
    toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawString(b,17,y+18,1);
  }
  if(!ghostRowCount)toolLine(90,"SURVEY","NO BLE RECORDS",C_DIM);
  toolButton(12,181,74,24,"PREV",ghostOffset?purple:C_DIM);
  toolButton(234,181,74,24,"NEXT",ghostOffset+4<ghostLive.count?purple:C_DIM);
  snprintf(b,sizeof(b),"%u / %u",ghostLive.count?(unsigned)(ghostOffset/4+1):0,(unsigned)(ghostLive.count+3)/4);
  toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawCentreString(b,160,189,1);
}

static void closeToolShell(){
  ghostView=0;ghostClearView();
  deleteCsvName[0]=0;fileNotice=nullptr;
  if(FGWeb::active())FGWeb::stop();
  reconRunning=false;viewSelector=false;FGDualCore::setGhostEnabled(false);
  toolPage=0;paintedTool=255;detailOwner=0;detailPage=0;FGWardrive::setStandaloneTools(false);
  // Restore GRID HUD only after the close animation finishes.
}
static bool standaloneUI(FGTouch::Action action){
  int16_t x=0,y=0;const bool point=action!=FGTouch::Action::None && FGTouch::screenPoint(x,y);
  if(!toolPage && (terminalShown || terminalTarget)){
    if(terminalTransition(0))return true;
    renderFrame();displayedFace=SIZE_MAX;displayedGpsState=-1;displayedWardriveState=-1;displayedPage=255;
    displayedGridPage=255;displayedDeck[0]=0;
    return true;
  }
  if(terminalFrame!=255 && terminalTarget==windowPage(toolPage)){
    if(terminalTransition(windowPage(toolPage)))return true;
  }
  // Only the first Hold event switches modes; LongHold from the same
  // continuous press must not immediately switch back.
  if(!toolPage){
    if(point && action==FGTouch::Action::Hold && y<=30 && !FGPlugins::inSettings() && !FGKeyboard::active()){
      if(FGWardrive::status().logging){Serial.println("[MODE] SENSE/NET blocked: stop active run first");FGWardrive::notifyWebBlocked();return false;}
      if(FGWeb::active())FGWeb::stop();
      FGWardrive::setStandaloneTools(true);
      toolPage=2;paintedTool=255;detailOwner=0;detailPage=0;homeIceView=0;owOffset=0;ghostLoadOwned();
      Serial.println("[MODE] NET RUNNER");
    }else return false;
  }else if(point && action==FGTouch::Action::Hold && y<35){
    closeToolShell();Serial.println("[MODE] GRID RUNNER");
  }else if(point && action==FGTouch::Action::Tap){
    if(toolPage==10 && deleteCsvName[0]){
      if(y>=174&&y<204&&((x>=12&&x<156)||(x>=164&&x<308))){
        if(x>=164){fileNotice=FGFiles::removeCsv(deleteCsvName)?"CSV DELETED":"DELETE FAILED / BLOCKED";fileOffset=0;}
        deleteCsvName[0]=0;detailDirty=true;
      }else if(y<38&&x>=244){deleteCsvName[0]=0;detailDirty=true;}
    }else if(viewSelector){
      if(y>=3&&y<38&&x>=244){viewSelector=false;paintedTool=255;}
      else if(matrixFooterPage(toolPage)&&y>=211&&y<235&&x>=9&&x<311){matrixBrief();}
      else if(x>=12&&x<308&&y>=48&&y<48+groupTabs(toolPage)*54&&(y-48)%54<48){
        const uint8_t index=(y-48)/54;
        const uint8_t target=groupTabPage(toolPage,index);
        if(toolPage==16){
          ghostView=index;ghostClearView();ghostLoadOwned();
        }else if(target!=toolPage){
          if(toolPage==11&&reconRunning){reconEnd=state;reconElapsed=millis()-reconStarted;reconRunning=false;}
          toolPage=target;detailOwner=0;detailPage=0;
        }
        viewSelector=false;paintedTool=255;detailDirty=true;
      }
    }else if(y>=3 && y<38 && x>=244 && x<320){
      if(toolPage==11)reconRunning=false;
      if(toolPage==16&&ghostConfirm){ghostConfirm=0;detailDirty=true;return true;}
      if(toolPage==16&&ghostWatchDetail){ghostWatchDetail=false;detailDirty=true;return true;}
      if(toolPage==16&&ghostDetail){ghostDetail=false;detailDirty=true;return true;}
      if(toolPage==16){ghostView=0;ghostClearView();FGDualCore::setGhostEnabled(false);}
      if(toolPage==2||toolPage==10){closeToolShell();Serial.println("[MODE] GRID RUNNER");}
      else toolPage=2;
    }else if(matrixFooterPage(toolPage) && y>=211 && y<235){
      if(x>=9 && x<311){matrixBrief();detailDirty=true;}
    }else if(groupTabs(toolPage)>1 && y>=3 && y<38 && x>=4 && x<244){
      viewSelector=true;paintedTool=255;
    }else if(toolPage==15 && y>=208 && y<235){
      int tab=-1;
      if(x>=12 && x<108)tab=0;
      else if(x>=112 && x<208)tab=1;
      else if(x>=212 && x<308)tab=2;
      if(tab>=0 && tab!=detailPage){detailPage=tab;detailDirty=true;}
    }else if(toolPage==15 && detailPage==1 && y>=174 && y<204){
      if(x>=12 && x<108 && owOffset>=5)owOffset-=5;
      else if(x>=112 && x<208)owOffset=0;
      else if(x>=212 && x<308 && owOffset+5<owCount)owOffset+=5;
      detailDirty=true;
    }else if(toolPage==16){
      ghostTap(x,y);detailDirty=true;
    }else if(toolPage==9 && y>=180 && y<206){
      if(x>=12&&x<68){if(detailPage)--detailPage;}
      else if(x>=72&&x<156){surveyFrozen=!surveyFrozen;if(!surveyFrozen)surveyCount=0;}
      else if(x>=160&&x<244){surveyFrozen=false;surveyCount=0;}
      else if(x>=248&&x<308&&(detailPage+1)*4<surveyCount)++detailPage;
      detailDirty=true;
    }else if(toolPage==8 && y>=180 && y<206){
      if(x>=12&&x<72)detailPage=0;
      else if(x>=76&&x<244)FGDualCore::setAutoEnabled(!FGDualCore::autoEnabled());
      else if(x>=248&&x<308)detailPage=1;
      detailDirty=true;
    }else if(toolPage==17 && y>=209 && y<233 && x>=12 && x<308){
      dixieTopic=(x-12)/75;detailDirty=true;
    }else if(toolPage==10 && y>=43 && y<167 && (y-43)%31<24 && x>=240 && x<308){
      FGFiles::Entry f;
      if(FGFiles::at(fileOffset+(y-43)/31,f)&&FGFiles::isCsv(f.name)){
        snprintf(deleteCsvName,sizeof(deleteCsvName),"%s",f.name);fileNotice=nullptr;detailDirty=true;
      }
    }else if(toolPage==10 && y>=174 && y<205 && x>=12 && x<308){
      FGFiles::refresh();fileOffset=0;fileNotice=nullptr;detailDirty=true;
    }else if(toolPage==10 && y>=209 && y<235){
      if(x<75 && fileOffset>=4)fileOffset-=4;
      else if(x>=245 && fileOffset+4<FGFiles::snapshot().count)fileOffset+=4;
      detailDirty=true;
    }else if(toolPage==11 && y>=174 && y<205){
      if(reconRunning){reconEnd=state;reconElapsed=millis()-reconStarted;reconRunning=false;}
      else {reconStarted=millis();reconFrames=state.frames;reconBeacons=state.beacons;reconDrops=state.dropped;reconElapsed=0;reconRunning=true;}
      detailDirty=true;
    }else if(toolPage==12 && y>=145 && y<205){
      if(y<175)FGPlugins::nextHopInterval();else FGPlugins::cycleBrightness();
      detailDirty=true;
    }else if(toolPage>=3 && y>=209 && y<235){
      const uint8_t total=detailPages(toolPage);
      if(total>1&&((x>=12&&x<72)||(x>=248&&x<308))){
        detailPage=(detailPage+total+(x<72?-1:1))%total;detailDirty=true;
      }
    }else if(detailPage==0 && toolPage==3 && y>=45 && y<190 && x>=14 && x<311){
      spectrumChannel=(x-14)/27+1;paintedTool=255;
    }else if(detailPage==0 && toolPage==5 && y>=174 && y<205){toolSignalChannel=(toolSignalChannel+1)%12;paintedTool=255;

    }else if(toolPage==2 && x>=111 && x<310 && y>=42 && y<158){
      if(homeIceView==1&&y>=140){owOffset=owOffset+5<owCount?owOffset+5:0;}
      else{homeIceView=(homeIceView+1)%3;owOffset=0;}
      detailDirty=true;
    }else if(toolPage==2 && y>=168 && y<204){
      if((x>=12&&x<156)||(x>=164&&x<308)){
        const bool ble=x>=164;
        matrixVisited|=1U<<(ble?1:0);
        toolPage=ble?16:9;detailPage=0;detailOwner=0;
        if(ble){ghostView=0;ghostClearView();ghostLoadOwned();FGDualCore::setGhostEnabled(false);}
        else{surveyFrozen=false;surveyCount=0;}
      }
    }
  }
  if(terminalTransition(windowPage(toolPage)))return true;
  if(!toolPage){renderFrame();displayedFace=SIZE_MAX;displayedGpsState=-1;displayedWardriveState=-1;displayedPage=255;displayedGridPage=255;displayedDeck[0]=0;return true;}
  if(detailOwner!=toolPage){detailOwner=toolPage;detailPage=0;detailDirty=true;}
  const uint32_t now=millis();
  if(viewSelector){
    if(paintedTool!=toolPage){
      tft.fillScreen(C_BG);tft.drawRect(3,3,314,234,C_FG);
      const uint16_t accent=terminalAccent(toolPage);
      tft.setTextColor(accent,C_BG);tft.drawString("SELECT VIEW",12,12,2);
      tft.setTextColor(C_FG,C_BG);tft.drawRightString("< BACK",310,12,2);
      tft.drawFastHLine(4,35,312,C_MAGENTA);
      for(uint8_t i=0;i<groupTabs(toolPage);++i){
        const int y=48+i*54;
        const bool selected=i==groupIndex(toolPage);
        tft.fillRect(12,y,296,48,C_BG);tft.drawRect(12,y,296,48,selected?C_GREEN:C_FG);
        tft.setTextColor(selected?C_GREEN:C_FG,C_BG);
        tft.drawCentreString(groupTabLabel(toolPage,i),160,y+16,2);
      }
      paintedTool=toolPage;
      if(matrixFooterPage(toolPage))matrixFooter(now);
    }
    static uint32_t selectorSpeech=UINT32_MAX;
    if(matrixFooterPage(toolPage)&&selectorSpeech!=matrixSpeechRevision){
      matrixFooter(now);selectorSpeech=matrixSpeechRevision;
    }
    return true;
  }
  if(!detailDirty && paintedTool==toolPage){
    if(now-toolPaintAt<1000){renderDixieMotion(now,false);return true;}
  }
  const bool full=paintedTool!=toolPage;paintedTool=toolPage;toolPaintAt=now;detailDirty=false;
  tft.setTextSize(1);tft.setTextDatum(TL_DATUM);
  if(full){
    tft.fillScreen(C_BG);tft.drawRect(3,3,314,234,C_FG);
    const uint16_t accent=terminalAccent(toolPage),panel=C_BG;
    tft.fillRect(4,4,312,30,panel);
    tft.setTextColor(C_FG,panel);
    if(toolPage==2)tft.drawString("SENSE/NET",12,12,2);
    else if(windowPage(toolPage)==15)tft.drawString("BLACK ICE",12,4,2);
    else if(toolPage==17)tft.drawString("DIXIE // ROM CONSTRUCT",12,4,2);
    else if(senseNetTool(toolPage)){
      char title[48];snprintf(title,sizeof(title),"S/N // %s",terminalNames[windowPage(toolPage)]);
      tft.drawString(title,12,4,2);
    }else tft.drawString(terminalNames[windowPage(toolPage)],12,4,2);
    tft.setTextColor(C_WHITE,panel);
    const char* tags[]={"","","ONO-SENDAI // LOCAL SIM / PASSIVE","RF // CHANNEL TELEMETRY","RF // ANOMALY MONITOR","RF // SIGNAL TELEMETRY","GPS // RECEIVER STATUS","INTEL // LOCAL DATABASE","BLE // ARRAY STATUS","RF // VOLATILE SURVEY","SD // CSV MANAGEMENT","RF // SESSION COUNTERS","DECK // CONFIGURATION","NETWORK // LOCAL STATUS","AUDIT // PASSIVE REVIEW","AUTONOMOUS // PASSIVE MONITOR","BLE // PASSIVE ACTIVITY","LOCAL ROM // DIAGNOSTIC CONSTRUCT"};
    if(groupTabs(toolPage)>1){
      char view[40];snprintf(view,sizeof(view),"%s  v",groupTabLabel(toolPage,groupIndex(toolPage)));
      tft.setTextColor(accent,panel);tft.drawString(view,12,24,1);
    }else if(toolPage!=2)tft.drawString(tags[toolPage],12,24,1);
    tft.setTextColor(C_FG,panel);tft.drawRightString("< BACK",310,12,2);
    tft.drawFastHLine(4,35,312,C_MAGENTA);
  }
  // Prepare mutable page data once, not on every strip.
  if(toolPage==9&&!surveyFrozen){surveyCount=FGRFIntel::copyAccessPoints(surveyAP,24);if(detailPage*4>=surveyCount)detailPage=0;}
  if(toolPage==15&&owOffset>=owCount)owOffset=0;
  if(toolPage==16&&ghostView==0)ghostPrepare(now);
  const auto nodeFrame=FGDualCore::status();
  const auto arrayFrame=FGDualCore::arrayStatus();
  auto drawBody=[&](){
  if(toolPage==2){
    senseNetCompanion(now);
    homeIceDraw(now);
    toolButton(12,168,144,36,"NET INTEL",C_FG);
    toolButton(164,168,144,36,"GHOST SIGNAL",0xB39F);
  }else if(detailPage && toolPage<=8){
    detailRows();
  }else if(toolPage==3){
    const auto rf=FGCore::rfView();uint32_t rate[11]={},peak=1;
    for(int i=0;i<11;++i){const auto& c=rf.channel[i];if(c.dwellMs)rate[i]=(uint64_t)c.frames*1000/c.dwellMs;if(rate[i]>peak)peak=rate[i];}
    for(int i=0;i<11;++i){
      int h=(uint64_t)rate[i]*120/peak;
      if(h)toolCanvas.fillRect(14+i*27,174-h,20,h,rf.channel[i].disconnects>=20?C_RED:C_FG);
      toolCanvas.setTextColor(C_WHITE,C_BG);toolCanvas.drawString(String(i+1),16+i*27,179,1);
    }
    if(spectrumChannel>=1 && spectrumChannel<=11){
      const auto& c=rf.channel[spectrumChannel-1];char b[45];
      if(c.dwellMs)snprintf(b,sizeof(b),"CH%02u: %lu fps / %lu ms",spectrumChannel,(unsigned long)rate[spectrumChannel-1],(unsigned long)c.dwellMs);
      else snprintf(b,sizeof(b),"CH%02u: NOT SAMPLED",spectrumChannel);
      toolCanvas.setTextColor(C_AMBER,C_BG);toolCanvas.drawString(b,12,194,1);
    }else toolLine(190,"FRAMES / DWELL SEC",rf.paused?"FROZEN":rf.elapsedMs?"SAMPLED":"WAITING");
    toolCanvas.setTextColor(C_WHITE,C_BG);toolCanvas.drawString("Tap channel for detail",12,185,1);
  }else if(toolPage==4){
    const auto rf=FGCore::rfView();toolNumber(49,"ALERTS SINCE BOOT",rf.alerts,C_AMBER);
    uint32_t n=0;for(const auto& c:rf.channel)n+=c.disconnects;
    toolNumber(77,"LAST WINDOW FRAMES",n);toolLine(106,"MONITOR",rf.paused?"FROZEN":"PASSIVE");
    toolCanvas.setTextColor(C_WHITE,C_BG);toolCanvas.drawString("Disconnect activity is not proof of attack.",12,155,1);
  }else if(toolPage==5){
    toolNumber(49,rfRangeLabel(),state.activeAPs);toolNumber(77,"LOCAL STATIONS",state.activeStations);
    char b[24];snprintf(b,sizeof(b),"%d dBm",state.strongestRSSI);toolLine(105,"STRONGEST",state.activeAPs?b:"--");
    toolNumber(129,"LOCAL FRAMES",state.frames);toolNumber(151,"LOCAL DROPS",state.dropped);
    const auto rf=FGCore::rfView();
    char detail[48];
    if(toolSignalChannel){const auto& c=rf.channel[toolSignalChannel-1];if(c.frames)snprintf(detail,sizeof(detail),"CH%02u MEAN: %ld dBm",toolSignalChannel,(long)(c.rssiSum/(int32_t)c.frames));else snprintf(detail,sizeof(detail),"CH%02u: NO SAMPLE",toolSignalChannel);}
    else snprintf(detail,sizeof(detail),"CHANNEL RSSI // TAP");
    toolButton(12,174,296,30,detail,C_FG);
  }else if(toolPage==6){
    const auto gps=FGGps::snapshot();toolLine(49,"SAT LINK",FGGps::hasFreshFix()?"LOCKED":"NO FIX",FGGps::hasFreshFix()?C_GREEN:C_RED);
    toolNumber(77,"SATELLITES",gps.satellites);toolLine(105,"UART",FGGps::receiving()?"ONLINE":"OFFLINE");
    char b[24];snprintf(b,sizeof(b),"%.1f km/h",gps.speedKph);toolLine(133,"SPEED",FGGps::hasFreshFix()?b:"--");
    toolLine(188,"LOGGING","DISABLED",C_AMBER);
  }else if(toolPage==7){
    const auto db=FGAPDB::status();toolNumber(49,"SAVED WIFI",db.uniqueCommitted);
    toolLine(77,"BLE CLASSIFIER","PENDING",C_AMBER);
    toolLine(105,"FLOCK SUSPECT","UNAVAILABLE",C_AMBER);
    toolLine(133,"DEVICE CLASSIFIER","PENDING",C_AMBER);
    toolLine(188,"LOGGING","DISABLED",C_AMBER);
  }else if(toolPage==8){
    const auto& a=arrayFrame;const auto& link=nodeFrame;char b[44];
    toolCanvas.drawRect(12,42,296,30,C_FG);
    toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawString("GRID_BRIDGE",18,46,1);
    toolCanvas.setTextColor(a.verified?C_GREEN:C_AMBER,C_BG);toolCanvas.drawString(a.verified?(a.guard?"BOOT GUARD":"VERIFIED"):link.reason,18,57,1);
    if(a.verified){if(a.extra)snprintf(b,sizeof(b),"%u/%u ASSIGNED +%u",a.assigned,a.workers,a.extra);else snprintf(b,sizeof(b),"%u/%u ASSIGNED",a.assigned,a.workers);toolCanvas.drawRightString(b,301,46,1);snprintf(b,sizeof(b),"POLL %lus AGO",(unsigned long)(a.ageMs/1000));toolCanvas.drawRightString(b,301,57,1);}
    // One row per worker (first 3 by id), titled by its current role.
    const char* names[]={"IDLE // WAIT","WIFI // 2.4G","WIFI // 5G","BLE // SCAN"};
    for(unsigned i=0;i<3;++i){const auto& s=a.slots[i];const bool row=a.verified&&i<a.shown;const int y=77+i*31;const uint16_t col=row&&s.role==3?0xB39F:C_FG;
      toolCanvas.drawRect(12,y,296,28,col);toolCanvas.setTextColor(col,C_BG);toolCanvas.drawString(row?names[s.role&3]:"WORKER",18,y+4,1);
      if(row){snprintf(b,sizeof(b),"ID %08lX",(unsigned long)(s.owner&0xffffffffULL));toolCanvas.drawString(b,18,y+16,1);}
      toolCanvas.setTextColor(row&&s.complete&&!s.truncated?C_GREEN:C_AMBER,C_BG);
      if(row&&s.complete){snprintf(b,sizeof(b),"%u%s REC / %lus",s.records,s.truncated?"+":"",(unsigned long)(s.ageMs/1000));toolCanvas.drawRightString(b,301,y+10,1);}
      else toolCanvas.drawRightString(!a.verified?"NO LINK":!row?"VACANT":s.role?"WAIT / STALE":"IDLE",301,y+10,1);
    }
    toolCanvas.setTextColor(C_AMBER,C_BG);
    if(a.verified){snprintf(b,sizeof(b),"PROFILE %s / %s",arrayProfileName(a.effective),GridCydRecords::stateName((GridProfile::State)a.window));toolCanvas.drawCentreString(b,160,171,1);}
    else toolCanvas.drawCentreString("LIVE UNION / GPS EXPORT LOCAL",160,171,1);
    // Shared array controls are drawn above the ROM footer.
  }
  else if(toolPage==9){
    for(unsigned i=detailPage*4;i<surveyCount && i<detailPage*4+4;++i){
      const auto& ap=surveyAP[i];int y=43+(i-detailPage*4)*31;
      char name[25],b[40];snprintf(name,sizeof(name),"%.24s",ap.ssid[0]?ap.ssid:"[hidden]");
      for(char* p=name;*p;++p)if((unsigned char)*p<32||(unsigned char)*p>126)*p='?';
      toolCanvas.setTextColor(C_WHITE,C_BG);toolCanvas.drawString(name,12,y,2);
      snprintf(b,sizeof(b),"CH %u / %d dBm / AGE %lu s",ap.channel,ap.rssi,(unsigned long)ap.ageSeconds);
      toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawString(b,12,y+17,1);
    }
    if(!surveyCount)toolLine(65,"AP INVENTORY","NO ACTIVE SAMPLE");
    toolButton(12,180,56,25,"<",detailPage?C_FG:C_DIM);
    toolButton(72,180,84,25,surveyFrozen?"RESUME":"FREEZE",C_FG);
    toolButton(160,180,84,25,"REFRESH",C_FG);
    toolButton(248,180,60,25,">",(detailPage+1)*4<surveyCount?C_FG:C_DIM);
    char b[32];snprintf(b,sizeof(b),"%u / %u | TOP %u",detailPage+1,max(1,(int)(surveyCount+3)/4),(unsigned)surveyCount);
    toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawCentreString(b,160,167,1);
  }else if(toolPage==10){
    const auto fs=FGFiles::snapshot();
    if(deleteCsvName[0]){
      toolCanvas.setTextColor(C_RED,C_BG);toolCanvas.drawCentreString("DELETE CSV PERMANENTLY?",160,65,2);
      toolCanvas.setTextColor(C_WHITE,C_BG);toolCanvas.drawCentreString(deleteCsvName,160,105,2);
      toolButton(12,174,144,30,"CANCEL",C_FG);toolButton(164,174,144,30,"DELETE",C_RED);
    }else{
    for(unsigned i=fileOffset;i<fs.count&&i<fileOffset+4;++i){
      FGFiles::Entry f;if(!FGFiles::at(i,f))continue;int y=43+(i-fileOffset)*31;
      char b[32];snprintf(b,sizeof(b),"%.24s",f.name);toolCanvas.setTextColor(C_WHITE,C_BG);toolCanvas.drawString(b,12,y,1);
      if(FGFiles::isCsv(f.name))toolButton(240,y,68,24,"DEL",C_RED);
      snprintf(b,sizeof(b),"%lu bytes",(unsigned long)f.bytes);toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawString(b,12,y+17,1);
    }
    if(!fs.count)toolLine(65,"SD INVENTORY",fs.present?"EMPTY":"NOT READY");
    toolButton(12,174,296,30,fileNotice?fileNotice:"REFRESH FILES",C_FG);
    toolButton(12,211,60,22,"PREV",fileOffset?C_FG:C_DIM);toolButton(248,211,60,22,"NEXT",fileOffset+4<fs.count?C_FG:C_DIM);
    char b[32];snprintf(b,sizeof(b),"%u FILES%s",fs.count,fs.more?" / MORE ON SD":"");toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawCentreString(b,160,217,1);
    }
  }else if(toolPage==11){
    const auto snap=reconRunning?state:reconEnd;
    toolLine(44,"SURVEY",reconRunning?"RUNNING":reconElapsed?"STOPPED":"READY");
    toolNumber(68,"ELAPSED (s)",(reconRunning?now-reconStarted:reconElapsed)/1000);
    toolNumber(92,"FRAMES",reconRunning||reconElapsed?snap.frames-reconFrames:0);
    toolNumber(116,"BEACONS",reconRunning||reconElapsed?snap.beacons-reconBeacons:0);
    toolNumber(140,"DROPS",reconRunning||reconElapsed?snap.dropped-reconDrops:0);
    toolButton(12,174,296,30,reconRunning?"STOP SURVEY":"START SURVEY",C_FG);
  }else if(toolPage==12){
    toolNumber(44,"FREE HEAP",ESP.getFreeHeap());toolNumber(68,"MIN HEAP",ESP.getMinFreeHeap());
    toolNumber(92,"HOP (ms)",FGPlugins::hopMs());toolNumber(116,"BRIGHTNESS (%)",FGPlugins::brightnessPercent());
    toolButton(12,145,296,27,"CYCLE HOP SPEED",C_FG);toolButton(12,178,296,27,"CYCLE BRIGHTNESS",C_FG);
  }else if(toolPage==13){
    toolLine(44,"LOCAL RADIO",state.running?"RUNNING":"NOT READY");
    toolNumber(68,"CHANNEL",state.channel);toolNumber(92,rfRangeLabel(),state.activeAPs);
    toolLine(116,"COMMAND LINK",FGWeb::active()?"ONLINE":"OFFLINE");
    toolLine(140,"LAN ASSOCIATION",FGUpload::connected()?"CONNECTED":"NOT CONNECTED",FGUpload::connected()?C_GREEN:C_DIM);
    toolLine(164,"SAVED WIFI",FGUpload::ssid().length()?"CONFIGURED":"NOT CONFIGURED");
    toolCanvas.setTextColor(C_DIM,C_BG);toolCanvas.drawString("Active LAN diagnostics pending.",12,196,1);
  }else if(toolPage==14){
    const auto rf=FGCore::rfView();
    uint32_t n=0;for(const auto& c:rf.channel)n+=c.disconnects;
    toolNumber(44,"DISCONNECT FRAMES",n);toolNumber(68,"ALERTS",rf.alerts);
    toolLine(92,"ASSESSMENT","OBSERVATION ONLY");toolLine(116,"ENCRYPTION AUDIT","NOT IMPLEMENTED",C_AMBER);
    toolLine(140,"ACTIVE TESTS","DISABLED",C_AMBER);
  }
  else if(toolPage==16){ghostDraw(now);}
  else if(toolPage==17){dixieConsole(true,now);}
  else if(toolPage==15){
    const auto rf=FGCore::rfView();const auto& node=nodeFrame;const auto sd=FGStorage::snapshot();
    if(detailPage==0){
      toolCanvas.drawRect(10,41,145,77,C_FG);toolCanvas.drawRect(161,41,149,77,C_FG);
      toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawString("RF // LAST WINDOW",15,46,1);
      uint32_t rate[11]={},peak=1;for(int i=0;i<11;++i){const auto& c=rf.channel[i];if(c.dwellMs)rate[i]=(uint64_t)c.frames*1000/c.dwellMs;if(rate[i]>peak)peak=rate[i];}
      for(int i=0;i<11;++i){int h=(uint64_t)rate[i]*39/peak;if(h)toolCanvas.fillRect(15+i*12,103-h,8,h,rf.channel[i].disconnects>=20?C_AMBER:C_FG);toolCanvas.setTextColor(C_WHITE,C_BG);toolCanvas.drawString(String(i+1),15+i*12,106,1);}
      char b[32];toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawString(rf.paused?"RF PAUSED":rf.elapsedMs?"RF ACTIVE":"RF SAMPLING",167,46,1);
      snprintf(b,sizeof(b),"WIFI AP: %u",state.activeAPs);toolCanvas.drawString(b,167,61,1);
      snprintf(b,sizeof(b),"ICE ALERTS: %lu",(unsigned long)rf.alerts);toolCanvas.drawString(b,167,75,1);
      toolCanvas.setTextColor(owGps?C_GREEN:C_AMBER,C_BG);toolCanvas.drawString(owGps?"GPS: LOCKED":"GPS: NO FIX",167,89,1);
      toolCanvas.setTextColor(owNode?C_GREEN:C_AMBER,C_BG);if(node.scanOk&&node.dualBand){snprintf(b,sizeof(b),"C5: 2G %u / 5G %u",node.ap24,node.ap5);toolCanvas.drawString(b,167,103,1);}else toolCanvas.drawString(!node.enabled?"C5: OFF":node.verified?"C5: VERIFIED":owNode?"C5: LEGACY":"C5: SEARCHING",167,103,1);
      toolCanvas.drawRect(10,122,300,65,C_FG);toolCanvas.setTextColor(C_MAGENTA,C_BG);toolCanvas.drawString("SYSTEM // EVENT STREAM",15,126,1);
      for(uint8_t i=0;i<min((int)owCount,3);++i){const auto& e=owEvent(i);snprintf(b,sizeof(b),"%lus",(unsigned long)((now-e.at)/1000));toolCanvas.setTextColor(C_WHITE,C_BG);toolCanvas.drawString(b,15,140+i*14,1);toolCanvas.setTextColor(e.color,C_BG);toolCanvas.drawString(e.message,66,140+i*14,1);}
      toolCanvas.setTextColor(owFault||owLow?C_AMBER:C_FG,C_BG);toolCanvas.drawString(owFault?"DIXIE // Storage needs attention.":owLow?"DIXIE // Memory running low.":owCount&&owEvent(0).color==C_AMBER?"DIXIE // Check the event stream.":"DIXIE // Keeping an eye on the matrix.",12,194,1);
    }else if(detailPage==1){
      
      toolCanvas.setTextColor(C_MAGENTA,C_BG);toolCanvas.drawString("EVENT HISTORY",12,44,2);
      char pageLabel[24];snprintf(pageLabel,sizeof(pageLabel),"%u / %u",owCount?owOffset/5+1:0,(owCount+4)/5);
      toolCanvas.setTextColor(C_FG,C_BG);toolCanvas.drawRightString(pageLabel,307,47,1);
      for(uint8_t i=0;i<5 && i+owOffset<owCount;++i){const auto& e=owEvent(i+owOffset);char b[24];snprintf(b,sizeof(b),"%lus ago",(unsigned long)((now-e.at)/1000));toolCanvas.setTextColor(C_WHITE,C_BG);toolCanvas.drawString(b,12,66+i*21,1);toolCanvas.setTextColor(e.color,C_BG);toolCanvas.drawString(e.message,82,66+i*21,1);}
      toolButton(12,174,96,30,"NEWER",owOffset?C_FG:C_DIM);
      toolButton(112,174,96,30,"LATEST",owOffset?C_FG:C_DIM);
      toolButton(212,174,96,30,"OLDER",owOffset+5<owCount?C_FG:C_DIM);
    }else{
      toolLine(43,"RF MONITOR",owRadio?"ONLINE":"PAUSED",owRadio?C_GREEN:C_AMBER);
      toolLine(61,"GPS",owGps?"LOCKED":"NO FIX");toolLine(79,"SD",sd.fault?"FAULT":sd.present?"PRESENT":"NOT READY");
      toolNumber(97,"FREE HEAP (B)",ESP.getFreeHeap());toolNumber(115,"RF QUEUE DROPS",state.dropped);
      toolLine(133,"LOGGING","DISABLED",C_AMBER);toolLine(151,"C5 DATA",node.scanOk?"VALID":node.enabled?"WAITING":"OFF",node.scanOk?C_GREEN:C_AMBER);
      toolCanvas.setTextColor(C_DIM,C_BG);toolCanvas.drawCentreString("Array controls: SYS / RADIO",160,185,1);
    }
    // Stable destinations, not toggle labels. Highlight the selected tab.
    toolCanvas.fillRect(8,207,304,28,C_BG);
    const char* owTabs[]={"LIVE","EVENTS","SYSTEM"};
    for(int i=0;i<3;++i){
      const int x=12+i*100;
      const bool active=detailPage==i;
      if(active)toolCanvas.fillRect(x,208,96,27,0x3220);
      toolCanvas.drawRect(x,208,96,27,active?C_GREEN:C_FG);
      toolCanvas.setTextColor(active?C_AMBER:C_WHITE,active?0x3220:C_BG);
      toolCanvas.drawCentreString(owTabs[i],x+48,214,2);
    }
  }
  if(toolPage>=3&&toolPage<=7)detailFooter();
  if(toolPage==8){
    toolButton(12,180,60,25,"<",detailPage?C_FG:C_DIM);
    toolButton(76,180,168,25,FGDualCore::autoEnabled()?"STOP LINK":"START LINK",FGDualCore::autoEnabled()?C_GREEN:C_DIM);
    toolButton(248,180,60,25,">",detailPage?C_DIM:C_FG);
  }
  if(matrixFooterPage(toolPage))matrixFooter(now);

  };
  constexpr int stripWidth=304,stripHeight=11,stripCount=18;
  static uint32_t stripHash[stripCount]={};
  static bool cacheValid=false;
  TFT_eSprite strip(&tft);
  strip.setColorDepth(16);
  void* pixels=strip.createSprite(stripWidth,stripHeight);
  unsigned bytesPerPixel=2;
  if(!pixels){strip.setColorDepth(8);pixels=strip.createSprite(stripWidth,stripHeight);bytesPerPixel=1;}
  if(pixels){
    strip.setTextSize(1);strip.setTextDatum(TL_DATUM);
    static unsigned previousDepth=0;
    const bool force=full||!cacheValid||previousDepth!=bytesPerPixel;
    for(int band=0;band<stripCount;++band){
      const int top=38+band*stripHeight;
      strip.fillSprite(C_BG);toolCanvas.sprite=&strip;toolCanvas.yOffset=top;
      drawBody();toolCanvas.sprite=nullptr;
      // Compare composed pixels; never erase an on-screen area first.
      const uint8_t* raw=static_cast<const uint8_t*>(pixels);
      uint32_t hash=2166136261u;
      for(unsigned k=0;k<(unsigned)(stripWidth*stripHeight)*bytesPerPixel;++k){hash^=raw[k];hash*=16777619u;}
      // Direct portrait animation changes LCD pixels independently of the
      // strip hashes. Refresh portrait bands even if their cached hash matches.
      const bool portraitBand=(toolPage==2||toolPage==17)&&top<138&&top+stripHeight>46;
      if(force||portraitBand||stripHash[band]!=hash)strip.pushSprite(8,top);
      stripHash[band]=hash;
    }
    cacheValid=true;previousDepth=bytesPerPixel;
    strip.deleteSprite();
  }else{
    // Preserve usability if the BLE/Wi-Fi stacks leave no contiguous strip memory.
    cacheValid=false;
    tft.fillRect(8,38,304,198,C_BG);drawBody();
  }
  renderDixieMotion(now,true);
  return true;
}
// Recover missing calibration without relying on screenPoint(), which requires it.
// Only raw tap events are accepted. A third target validates the two-point mapping.
static bool touchCalibrationUI(FGTouch::Action action){
  static bool active=false;
  static uint8_t stage=0;
  static int16_t x1=0,y1=0,x2=0,y2=0;
  static const char* hint="Tap the crosshair, then release.";
  if(!active){
    if(FGTouch::calibrated()&&!touchCalibrationRequested)return false;
    if(FGWardrive::status().logging)return false;
    touchCalibrationRequested=false;active=true;stage=0;
    if(toolPage==8||toolPage==15||FGDualCore::status().enabled)FGDualCore::stop();
    if(FGKeyboard::active())FGKeyboard::cancel();
    if(FGPlugins::inSettings())FGPlugins::closeSettings();
    viewSelector=false;FGDualCore::setGhostEnabled(false);toolPage=0;terminalShown=terminalTarget=0;terminalFrame=255;paintedTool=255;
    FGWardrive::setStandaloneTools(true);
    Serial.println("[TOUCH] Calibration wizard started");
  }else if(action==FGTouch::Action::Tap){
    int16_t x=0,y=0;
    if(FGTouch::rawPoint(x,y)){
      Serial.printf("[TOUCH] calibration target %u raw=%d,%d\n",stage+1,x,y);
      if(stage==0){x1=x;y1=y;stage=1;hint="Tap the second crosshair.";}
      else if(stage==1){
        if(abs(x-x1)>400&&abs(y-y1)>400){x2=x;y2=y;stage=2;hint="Tap center to verify alignment.";}
        else{stage=0;hint="Points too close. Start again.";}
      }else{
        const long px=30L+(long)(x-x1)*260L/(x2-x1);
        const long py=40L+(long)(y-y1)*160L/(y2-y1);
        if(abs(px-160L)<=30&&abs(py-120L)<=30&&FGTouch::setCalibration(x1,y1,x2,y2)){
          active=false;FGWardrive::setStandaloneTools(false);
          Serial.println("[TOUCH] Calibration saved and verified");
          renderFrame();displayedFace=SIZE_MAX;displayedGpsState=-1;displayedWardriveState=-1;
          displayedPage=255;displayedGridPage=255;displayedDeck[0]=0;wasSettings=false;
          renderChanged();return true;
        }
        stage=0;hint="Verify/save failed. Start again.";
      }
    }
  }
  static uint8_t drawnStage=255;
  static uint32_t lastDraw=0;
  if(drawnStage!=stage||action==FGTouch::Action::Tap||millis()-lastDraw>=5000){
    drawnStage=stage;lastDraw=millis();
    tft.fillScreen(C_BG);tft.drawRect(3,3,314,234,C_FG);
    tft.setTextSize(1);tft.setTextDatum(TL_DATUM);
    tft.setTextColor(C_FG,C_BG);tft.drawCentreString("TOUCH // CALIBRATION",160,10,2);
    const int tx=stage==0?30:stage==1?290:160;
    const int ty=stage==0?40:stage==1?200:120;
    tft.drawCircle(tx,ty,11,C_AMBER);
    tft.drawFastHLine(tx-15,ty,31,C_AMBER);tft.drawFastVLine(tx,ty-15,31,C_AMBER);
    char b[24];snprintf(b,sizeof(b),"TARGET %u / 3",stage+1);
    tft.setTextColor(C_WHITE,C_BG);tft.drawCentreString(b,160,stage==2?155:92,2);
    tft.drawCentreString(hint,160,stage==2?177:114,1);
  }
  return true;
}
static bool runDecisionUI(FGTouch::Action action){
  static bool drawn=false,failed=false;
  const auto run=FGWardrive::status();
  if(!run.decisionPending){drawn=false;failed=false;return false;}
  if(!drawn){
    tft.fillRect(20,45,280,150,C_BG);
    tft.drawRect(20,45,280,150,C_FG);
    tft.setTextColor(C_FG,C_BG);tft.drawCentreString("GRID RUN // COMPLETE",160,53,2);
    char line[64];snprintf(line,sizeof(line),"CSV ROWS: %lu",(unsigned long)run.realObservations);
    tft.drawCentreString(line,160,82,2);
    tft.drawCentreString("Keep this run file?",160,108,2);
    tft.drawRect(34,143,118,37,C_GREEN);tft.setTextColor(C_GREEN,C_BG);
    tft.drawCentreString("SAVE",93,153,2);
    tft.drawRect(168,143,118,37,C_RED);tft.setTextColor(C_RED,C_BG);
    tft.drawCentreString("DISCARD",227,153,2);
    if(failed){tft.setTextColor(C_RED,C_BG);tft.drawCentreString("DELETE FAILED // RETRY OR SAVE",160,130,1);}
    drawn=true;
    return true;
  }
  if(action==FGTouch::Action::Tap){
    int16_t x=0,y=0;
    if(FGTouch::screenPoint(x,y)&&y>=143&&y<180&&((x>=34&&x<152)||(x>=168&&x<286))){
      if(FGWardrive::finishRun(x<152)){
        FGFiles::refresh();drawn=false;failed=false;
        renderFrame();displayedFace=SIZE_MAX;displayedGpsState=-1;displayedWardriveState=-1;displayedPage=255;displayedGridPage=255;
        renderChanged();
      }else{failed=true;drawn=false;}
    }
  }
  return true;
}
void loop() {
#ifdef FG_UI_TEST
  pollUiTestSerial();
  tickUiTest();
#endif
  FGGps::tick();
  FGWardrive::checkGps();
  pollCore();
  // The host worker is launched only from this main loop; do not mount SD
  // for background work while it owns BLE transfer resources.
  if(!FGDualCore::transferBusy())FGStorage::tick();
  // Only persisted, complete passive four-message exchanges can trigger ICE.
  if (!FGIntrusion::active()
#ifdef FG_UI_TEST
      && !testSteps
#endif
      ) {
    uint8_t bssid[6];
    if (FGHandshake::takeCompleted(bssid)) {
      char name[24];
      snprintf(name,sizeof(name),"%02X:%02X:%02X:%02X:%02X:%02X",
        bssid[0],bssid[1],bssid[2],bssid[3],bssid[4],bssid[5]);
      Serial.printf("[CAPTURE] COMPLETE_4WAY_SAVED AP=%s (not cryptographically authenticated)\n",name);
      notifyCompletedCapture(false,name);
    }
  }
  if(!FGDualCore::transferBusy()){
    FGAPDB::tick();
    FGRunIntel::tick();
    FGFiles::tick(toolPage==10);
  }
  FGWardrive::tick(state);
  FGWeb::tick();
  owTick();
  matrixTick();
  ghostHistoryTick();
  const bool fastHeader = !FGPlugins::inSettings()
    && !FGKeyboard::active()
    && !FGIntrusion::active()
    && !touchCalibrationRequested
    && !FGWardrive::status().logging;
  const FGTouch::Action action =
    FGTouch::tick(fastHeader ? (toolPage ? 34 : 30) : -1);
  if(action!=FGTouch::Action::None)FGBehavior::operatorActivity();
  if(touchTrace&&action!=FGTouch::Action::None){
    int16_t rx=0,ry=0,sx=0,sy=0;
    const bool raw=FGTouch::rawPoint(rx,ry),mapped=FGTouch::screenPoint(sx,sy);
    Serial.printf("[TOUCH] action=%u raw=%d %d,%d mapped=%d %d,%d\n",(unsigned)action,raw,rx,ry,mapped,sx,sy);
  }
  if(runDecisionUI(action)){delay(20);return;}
  if(presentGpsWarning()){paintedTool=255;delay(20);return;}
  if(touchCalibrationUI(action)){delay(20);return;}
  // Desired array profile: an active run, else the open launcher program.
  // GRID RUN has no BLE option in the UI; it always asks for BLE coverage.
  FGDualCore::setSelection(FGWardrive::status().logging,true,windowPage(toolPage));
  FGDualCore::maintain(!FGCore::offline() && !FGWeb::active());
  if(!FGIntrusion::active() && standaloneUI(action)){delay(20);return;}
  pollFaultAlerts(!FGPlugins::inSettings() && !FGKeyboard::active()
#ifdef FG_UI_TEST
    && !testSteps
#endif
  );
  if (FGIntrusion::tick(tft)) {
    updateRedLED(millis());
    if(FGIntrusion::takeIceShattered()){
      iceLedActive=true;iceLedShattered=true;iceBlinkAt=millis();
      Serial.println("[ICEBREAKER] shield shattered: rapid blue blink");
    }
    updateBlueLED(millis());
    if (FGIntrusion::takeoverComplete()) {
      if(FGIntrusion::takeVerifiedIceFinished())FGBehavior::iceCompleted();
      const uint8_t fault=FGIntrusion::takeFaultFinished();
      if(fault)FGBehavior::faultCompleted(fault==2);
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
  #ifdef FG_UI_TEST
  if(testSteps){renderChanged();delay(20);return;}
  #endif
  if (FGKeyboard::active()) {
    if ((action == FGTouch::Action::Tap && FGKeyboard::handleTap(tft)) ||
        (action == FGTouch::Action::LongHold && FGKeyboard::cancel())) {
      wasSettings=false;
      lastSettingsSelection=255;
      displayedDeck[0]=0;
      // Restore the HUD after SAVE or CANCEL, even when names are unchanged.
      if(!FGPlugins::inSettings()){
        renderFrame();displayedFace=SIZE_MAX;displayedRunSecond=UINT32_MAX;
        displayedRunAPs=UINT32_MAX;displayedWardriveState=-1;
        displayedTransmission[0]=0;
      }
    }
  } else if (FGPlugins::inSettings()) {
    if(action==FGTouch::Action::Tap){
      int16_t tx=0,ty=0;
      if(FGTouch::screenPoint(tx,ty) && tx>=277 && ty<=30)
        FGPlugins::closeSettings();
      else if(FGPlugins::page()==0 && FGTouch::screenPoint(tx,ty)){
        if(ty>=35 && ty<65 && tx>=13 && tx<307)FGPlugins::nextHopInterval();
        else if(ty>=163 && ty<199 && tx>=234 && tx<296)FGDualCore::setAutoEnabled(!FGDualCore::autoEnabled());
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
      if(tx>=L_BUTTON.x&&tx<L_BUTTON.x+L_BUTTON.w&&ty>=L_BUTTON.y&&ty<L_BUTTON.y+L_BUTTON.h){
        const bool wasRunning=FGWardrive::status().logging;
        FGWardrive::toggleRealSession();
        const bool running=FGWardrive::status().logging;
        if(wasRunning!=running && FGPlugins::ledEnabled()){
          handshakeLedUntil=millis()+(running?300UL:1000UL);
          digitalWrite(CYD_LED_GREEN,LOW);
          Serial.printf("[LED] GREEN RUN %s\\n",running?"START":"STOP");
        }
      }
      else if(tx>=287&&tx<317&&ty>=33&&ty<57){
        gridConfig=!gridConfig;displayedGridPage=255;
      }else if(tx>=L_RF.x&&tx<L_RF.x+L_RF.w&&ty>=183&&ty<205){
        if(tx<155||tx>=282){
          const int delta=tx<155?-1:1;
          if(gridConfig)configPage=(configPage+CONFIG_PAGES+delta)%CONFIG_PAGES;
          else gridPage=(gridPage+GRID_PAGES+delta)%GRID_PAGES;
          displayedGridPage=255;
        }
      }else if(gridConfig&&tx>=126&&tx<311&&ty>=75&&ty<181){
        if(configPage==0){
          if(ty<94)FGPlugins::nextHopInterval();
          else if(ty>=98&&ty<173&&(ty-98)%25<22){
            const int col=(tx-126)/46,row=(ty-98)/25;
            if(col<4&&row<3&&(tx-126)%46<43){
              const uint8_t index=row*4+col;
              if(index==11)FGDualCore::setAutoEnabled(!FGDualCore::autoEnabled());
              else FGPlugins::toggleChannel(index+1);
            }
          }
        }else{
          const uint8_t row=(ty-75)/26;
          if(row<4&&(ty-75)%26<23){
            if(configPage==1){
              if(row==0)FGPlugins::applySetting(1,0);
              else if(row==1)FGPlugins::applySetting(2,0);
              else if(row==2)FGPlugins::applySetting(2,1);
              else FGPlugins::applySetting(3,0);
            }else if(row<2){
              FGPlugins::applySetting(4,row);
              if(FGPlugins::consumeKeyboardRequest())FGKeyboard::open(row==1);
            }else if(row==2){
              if(FGWardrive::status().logging)FGWardrive::notifyWebBlocked();
              else {
                if(FGWeb::active())FGWeb::stop();
                FGWardrive::setStandaloneTools(true);
                toolPage=10;paintedTool=255;detailOwner=0;detailPage=0;fileOffset=0;
                FGFiles::refresh();delay(20);return;
              }
            }else if(!FGWeb::active())FGPlugins::applySetting(3,0);
          }
        }
        lastGridPaint=millis()-1000;
      }else if(!gridConfig&&tx>=L_RF.x&&tx<L_RF.x+L_RF.w&&ty>=57&&ty<183){
        gridPage=(gridPage+1)%GRID_PAGES;displayedGridPage=255;
      }
    }
  }
  if (!presentGpsWarning() && !FGIntrusion::active()) renderChanged();
  delay(20);
}
