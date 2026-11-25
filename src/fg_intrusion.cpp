#include "fg_intrusion.h"
#include "neuromancer_intrusions.h" // generated from original Python + PNGs by tools/import_intrusions.py
#include "neuromancer_art.h"
#include <Preferences.h>
#include <esp_system.h>
#include <cstring>
#include <cstdio>

namespace {
enum class Mode : uint8_t { IDLE, WARNING, OPEN, HOLD, HAPPY, CLOSE, ICE_POP, ICE_CRACK, ICE_HOLD, ICE_DISSOLVE };
Mode mode = Mode::IDLE;
uint32_t nextAt = 0, transitionAt = 0, holdUntil = 0;
uint8_t frame = 0;
bool on = true;
bool ice = false;
bool simulated = false;
bool justClosed = false;
bool verifiedIceFinished=false;
char target[25] = {};
char who[25] = {};
char line[160] = {};
int portrait = -1;
int previousLine = -1;
int previousWho = -1;
uint32_t selectionCount[4] = {};
constexpr uint16_t CYAN = TFT_CYAN;
constexpr uint16_t DIM = 0x4A69;
constexpr uint32_t FRAME_MS = 70;
constexpr uint32_t WARNING_MS = 1200;
constexpr int WINDOW_X=36, WINDOW_Y=32, WINDOW_W=248, WINDOW_H=176;
constexpr uint8_t FRAME_COUNT = 4;
constexpr uint32_t INTRUSION_HOLD_MS = 12000;
constexpr uint32_t ICE_HOLD_MS = 1400; // Short success reveal; dissolve follows

void schedule(uint32_t now) { nextAt = now + 120000UL + (esp_random() % 480001UL); }

void chooseCharacter(int forced=-1) {
  constexpr uint8_t castSize = 4;
  const char* cast[castSize] = {"MOLLY", "DIXIE FLATLINE", "WINTERMUTE", "NEUROMANCER"};
  // Weighted, independent selection: Molly 50, Dixie 30, Wintermute 15,
  // Neuromancer 5. No fixed rotation. Excluding the immediately previous cast
  // reduces repeats; conditional probabilities are renormalized accordingly.
  constexpr uint8_t weights[castSize] = {50, 30, 15, 5};
  uint32_t total = 0;
  for (uint8_t i=0; i<castSize; ++i)
    if ((int)i != previousWho) total += weights[i];
  uint32_t ticket = esp_random() % total;
  int n = 0;
  for (uint8_t i=0; i<castSize; ++i) {
    if ((int)i == previousWho) continue;
    if (ticket < weights[i]) { n = i; break; }
    ticket -= weights[i];
  }
  if(forced>=0 && forced<castSize)n=forced;
  previousWho = n;
  ++selectionCount[n];
  strncpy(who, cast[n], sizeof(who) - 1); who[sizeof(who)-1] = 0;
  int choices[16] = {};
  int count = 0;
  for (size_t i=0;i<FG_INTRUSION_PORTRAITS_COUNT && count<16;++i) {
    if (strcmp(FG_INTRUSION_PORTRAITS[i].who, who)==0) choices[count++] = (int)i;
  }
  portrait = count ? choices[esp_random()%count] : -1;
  int candidate[80] = {};
  int words=0;
  for (size_t i=0;i<FG_INTRUSION_LINES_COUNT && words<80;++i) {
    if (strcmp(FG_INTRUSION_LINES[i].who, who)==0) candidate[words++]=(int)i;
  }
  if (words) {
    int selected=candidate[esp_random()%words];
    if (words>1 && selected==previousLine) {
      for(int a=0;a<5 && selected==previousLine;++a) selected=candidate[esp_random()%words];
      if(selected==previousLine) selected=candidate[(1+esp_random()% (words-1))%words];
    }
    previousLine=selected;
    strncpy(line, FG_INTRUSION_LINES[selected].text, sizeof(line)-1);
    line[sizeof(line)-1]=0;
  } else strncpy(line,"Unknown signal",sizeof(line)-1);
  Serial.printf("[NEURO] weighted cast=%s portrait=%d portraits=%d lines=%d uses=%lu\n",
                who, portrait, count, words, (unsigned long)selectionCount[n]);
  if (portrait < 0 || words == 0)
    Serial.println("[NEURO] WARNING: character assets missing; rerun import_intrusions.py");
}
void start(bool showIce, bool demo, const char* ssid, int forced=-1) {
  if(mode!=Mode::IDLE) return;
  ice=showIce;
  simulated=demo;
  if(ice) {
    strncpy(who,"ICE BROKEN",sizeof(who)-1);
    strncpy(line,demo?"ANIMATION TEST - NO VERIFIED CAPTURE":"CAPTURE VERIFIED",sizeof(line)-1);
    strncpy(target,ssid?ssid:"SIMULATION",sizeof(target)-1);
  } else chooseCharacter(forced);
  mode=ice?Mode::ICE_POP:Mode::WARNING; frame=0; transitionAt=0; justClosed=false;
  Serial.printf("[NEURO] %s %s\n",ice?"ICE":"INTRUSION",demo?"PREVIEW":"ACTIVE");
}
void bitmap(TFT_eSPI& tft,const uint8_t* bits,int w,int h,int x0,int y0,uint16_t color) {
  for(int y=0;y<h;++y) {
    int from=-1;
    for(int x=0;x<=w;++x) {
      bool p=x<w && ((pgm_read_byte(bits + (y*w+x)/8) & (0x80 >> ((y*w+x)%8)))!=0);
      if(p && from<0) from=x;
      if(!p && from>=0) { tft.fillRect(x0+from,y0+y,x-from,1,color);from=-1; }
    }
  }
}
void drawFull(TFT_eSPI& tft) {
  // Modal overlays the desktop; the 12px outer rim is never cleared.
  tft.fillRect(WINDOW_X,WINDOW_Y,WINDOW_W,WINDOW_H,TFT_BLACK);
  tft.drawRect(WINDOW_X,WINDOW_Y,WINDOW_W,WINDOW_H,CYAN);
  tft.drawRect(WINDOW_X+2,WINDOW_Y+2,WINDOW_W-4,WINDOW_H-4,DIM);
  tft.fillRect(WINDOW_X+3,WINDOW_Y+3,WINDOW_W-6,25,CYAN);
  tft.setTextColor(TFT_BLACK,CYAN);
  tft.drawString(who,WINDOW_X+9,WINDOW_Y+8,2);
  tft.drawRightString("TRANSMISSION",WINDOW_X+WINDOW_W-9,WINDOW_Y+11,1);
  if(portrait>=0) {
    const auto& p=FG_INTRUSION_PORTRAITS[portrait];
    // Clip oversized art to its dedicated portrait region.
    tft.setViewport(WINDOW_X+7,WINDOW_Y+32,76,116,true);
    const float scale=min(76.0f/p.w,116.0f/p.h);
    const int dw=max(1,(int)(p.w*scale)), dh=max(1,(int)(p.h*scale));
    for(int y=0;y<dh;++y) for(int x=0;x<dw;++x){
      const int pos=(y*p.h/dh)*p.w+x*p.w/dw;
      if(pgm_read_byte(p.bits+pos/8)&(0x80>>(pos%8)))tft.drawPixel((76-dw)/2+x,(116-dh)/2+y,CYAN);
    }
    tft.resetViewport();
  }
  tft.drawFastVLine(WINDOW_X+88,WINDOW_Y+32,117,DIM);
  tft.setTextColor(TFT_WHITE,TFT_BLACK);
  const int x=WINDOW_X+96,maxW=WINDOW_W-104,lineHeight=12;
  char copy[sizeof(line)];
  strncpy(copy,line,sizeof(copy)-1);copy[sizeof(copy)-1]=0;
  int y=WINDOW_Y+35;char* ptr=copy;
  while(*ptr && y<WINDOW_Y+WINDOW_H-35) {
    while(*ptr==' ')++ptr;
    if(!*ptr)break;
    int len=0,lastSpace=-1;
    while(ptr[len]){
      if(ptr[len]==' ')lastSpace=len;
      const char old=ptr[len+1];ptr[len+1]=0;
      const int w=tft.textWidth(ptr,1);ptr[len+1]=old;
      if(w>maxW)break;
      ++len;
    }
    if(ptr[len]&&lastSpace>0)len=lastSpace;
    if(len<1)len=1;
    char saved=ptr[len];ptr[len]=0;tft.drawString(ptr,x,y,1);
    ptr[len]=saved;ptr+=len;y+=lineHeight;
  }
  tft.drawFastHLine(WINDOW_X+8,WINDOW_Y+WINDOW_H-27,WINDOW_W-16,DIM);
  tft.setTextColor(DIM,TFT_BLACK);
  tft.drawString("EXTERNAL COMMS // NEUROMANCER",WINDOW_X+9,WINDOW_Y+WINDOW_H-19,1);
}
void drawWarning(TFT_eSPI& tft, bool red) {
  (void)red;
  constexpr uint16_t darkRed=0x3004;
  tft.fillRect(WINDOW_X,WINDOW_Y,WINDOW_W,WINDOW_H,darkRed);
  tft.drawRect(WINDOW_X,WINDOW_Y,WINDOW_W,WINDOW_H,TFT_RED);
  tft.drawRect(WINDOW_X+3,WINDOW_Y+3,WINDOW_W-6,WINDOW_H-6,TFT_RED);
  tft.fillRect(WINDOW_X+5,WINDOW_Y+5,WINDOW_W-10,23,TFT_RED);
  tft.setTextColor(TFT_BLACK,TFT_RED);
  tft.drawString("SECURITY // ALERT",WINDOW_X+10,WINDOW_Y+10,2);
  tft.drawTriangle(160,76,140,112,180,112,TFT_RED);
  tft.drawFastVLine(160,87,12,TFT_RED);
  tft.fillRect(159,103,3,3,TFT_RED);
  tft.setTextColor(TFT_RED,darkRed);
  tft.drawCentreString("INTRUSION",160,123,4);
  tft.setTextColor(TFT_WHITE,darkRed);
  tft.drawCentreString("UNAUTHORIZED TRANSMISSION",160,155,1);
  tft.drawFastHLine(WINDOW_X+10,WINDOW_Y+WINDOW_H-20,WINDOW_W-20,TFT_RED);
}
void drawHappy(TFT_eSPI& tft) {
  tft.fillScreen(TFT_BLACK);
  tft.drawRect(3,3,314,234,CYAN);
  tft.setTextColor(CYAN,TFT_BLACK);
  tft.drawCentreString("CASE // SIGNAL CONFIRMED",160,34,2);
  for(size_t i=0;i<NEURO_ART_COUNT;++i) {
    const auto& a=NEURO_ART[i];
    if(strcmp(a.name,"happy")==0) {
      bitmap(tft,a.data,a.w,a.h,(320-a.w)/2,83,CYAN);
      break;
    }
  }
}

// ICE uses a separate, centered 164x164 modal instead of the comms takeover.
// The surrounding HUD is left alone until the existing main-loop repaint on exit.
constexpr int ICE_X = 78, ICE_Y = 38, ICE_SIZE = 164;
constexpr int ICE_CX = ICE_X + ICE_SIZE / 2;
constexpr int ICE_CY = ICE_Y + 78;
constexpr uint16_t ICE_BLUE = 0x04FF;
constexpr uint16_t ICE_DARK = 0x0210;

void iceBox(TFT_eSPI& tft, int size) {
  // Do not clear any pixels outside the final square. The popup grows in place.
  tft.fillRect(ICE_X, ICE_Y, ICE_SIZE, ICE_SIZE, TFT_BLACK);
  const int x = ICE_CX - size/2, y = ICE_Y + (ICE_SIZE-size)/2;
  tft.fillRect(x, y, size, size, ICE_DARK);
  tft.drawRect(x, y, size, size, TFT_CYAN);
  if (size >= 120) {
    tft.drawRect(x+3,y+3,size-6,size-6,TFT_WHITE);
    tft.setTextColor(TFT_CYAN, ICE_DARK);
    tft.drawCentreString("ICE // SECURITY",ICE_CX,y+8,1);
    tft.drawFastHLine(x+12,y+25,size-24,TFT_CYAN);
  }
}

void shard(TFT_eSPI& tft,int ox,int oy,int dx,int dy,uint16_t color) {
  const int x=ICE_CX+ox+dx, y=ICE_CY+oy+dy;
  tft.fillTriangle(x-11,y-11,x+10,y-7,x+3,y+10,color);
  tft.drawLine(x-11,y-11,x+3,y+10,TFT_WHITE);
}

void iceSequence(TFT_eSPI& tft, uint8_t stage) {
  // Every fracture frame is rebuilt inside the square; no whole-screen flash.
  iceBox(tft, ICE_SIZE);
  const int cx=ICE_CX, cy=ICE_CY;
  tft.drawRect(cx-45,cy-45,90,90,TFT_CYAN);
  if(stage<=3) {
    tft.fillRect(cx-40,cy-40,80,80,ICE_BLUE);
    tft.drawRect(cx-40,cy-40,80,80,TFT_WHITE);
    // Inner shield/circuit glyph reads as a security barrier, not a generic box.
    tft.drawLine(cx,cy-28,cx+25,cy-16,TFT_BLACK);
    tft.drawLine(cx+25,cy-16,cx+20,cy+20,TFT_BLACK);
    tft.drawLine(cx+20,cy+20,cx,cy+32,TFT_BLACK);
    tft.drawLine(cx,cy+32,cx-20,cy+20,TFT_BLACK);
    tft.drawLine(cx-20,cy+20,cx-25,cy-16,TFT_BLACK);
    tft.drawLine(cx-25,cy-16,cx,cy-28,TFT_BLACK);
    if(stage>=1) {
      tft.drawLine(cx-40,cy-29,cx-8,cy-8,TFT_BLACK);
      tft.drawLine(cx-8,cy-8,cx+13,cy+9,TFT_WHITE);
    }
    if(stage>=2) {
      tft.drawLine(cx+37,cy-40,cx+8,cy-9,TFT_BLACK);
      tft.drawLine(cx+8,cy-9,cx-16,cy+35,TFT_BLACK);
      tft.drawLine(cx-39,cy+23,cx+13,cy+9,TFT_WHITE);
    }
    if(stage>=3) {
      tft.drawLine(cx+35,cy+40,cx-13,cy-10,TFT_BLACK);
      tft.drawLine(cx-14,cy-40,cx+13,cy+9,TFT_WHITE);
      tft.drawFastHLine(cx-40,cy+1,80,TFT_BLACK);
    }
  } else {
    // Separation occurs across five frames; individual pieces move outward.
    const int d=(stage-3)*6;
    shard(tft,-25,-25,-d,-d,ICE_BLUE);
    shard(tft,24,-26,d,-d,ICE_BLUE);
    shard(tft,-25,23,-d,d,ICE_BLUE);
    shard(tft,23,24,d,d,ICE_BLUE);
    shard(tft,0,-2,0,-d/2,TFT_WHITE);
    if(stage>=6) {
      tft.drawFastHLine(cx-40,cy,80,TFT_WHITE);
      tft.drawFastVLine(cx,cy-40,80,TFT_WHITE);
    }
  }
  if(stage>=5) {
    tft.setTextColor(TFT_WHITE,ICE_DARK);
    tft.drawCentreString("ICE BROKEN",cx,ICE_Y+132,2);
  } else {
    tft.setTextColor(TFT_CYAN,ICE_DARK);
    tft.drawCentreString("BREACH IN PROGRESS",cx,ICE_Y+139,1);
  }
  if(simulated) {
    tft.setTextColor(TFT_WHITE,ICE_DARK);
    tft.drawCentreString("SIMULATION / NO CAPTURE",cx,ICE_Y+153,1);
  }
}

// Scatter-wipe the finished ICE display in place. Every tile is erased once,
// in a scrambled but stable order. No full-screen clear or window expansion.
// The normal HUD is fully rebuilt after the last tile disappears.
constexpr uint8_t ICE_DISSOLVE_FRAMES = 9;
constexpr uint32_t ICE_DISSOLVE_FRAME_MS = 75;
constexpr int ICE_TILE = 12;
constexpr int ICE_TILES = (ICE_SIZE + ICE_TILE - 1) / ICE_TILE;
void dissolveIce(TFT_eSPI& tft, uint8_t step) {
  // Each tile is assigned a pseudo-random removal phase 0..7.
  // Drawing only newly removed tiles avoids flicker.
  for (int ty=0; ty<ICE_TILES; ++ty) {
    for (int tx=0; tx<ICE_TILES; ++tx) {
      const uint8_t phase = (uint8_t)(((tx * 29) ^ (ty * 43) ^ (tx * ty * 7)) & 7);
      if (phase != step && step < 8) continue;
      if (step == 8 && phase < 8) continue; // terminal clear handled by caller
      const int x = ICE_X + tx * ICE_TILE;
      const int y = ICE_Y + ty * ICE_TILE;
      const int w = ((x + ICE_TILE) > (ICE_X + ICE_SIZE)) ? (ICE_X + ICE_SIZE - x) : ICE_TILE;
      const int h = ((y + ICE_TILE) > (ICE_Y + ICE_SIZE)) ? (ICE_Y + ICE_SIZE - y) : ICE_TILE;
      if (w>0 && h>0) tft.fillRect(x,y,w,h,TFT_BLACK);
    }
  }
  if (step == 8) tft.fillRect(ICE_X,ICE_Y,ICE_SIZE,ICE_SIZE,TFT_BLACK);
}

void drawTransition(TFT_eSPI& tft, uint8_t step, bool opening) {
  // Confine animation to the modal; desktop remains visible at the edges.
  tft.fillRect(WINDOW_X,WINDOW_Y,WINDOW_W,WINDOW_H,TFT_BLACK);
  const uint8_t n=opening?step:FRAME_COUNT-1-step;
  const int w=48+((WINDOW_W-48)*(int)n)/(FRAME_COUNT-1);
  const int h=30+((WINDOW_H-30)*(int)n)/(FRAME_COUNT-1);
  const int x=(320-w)/2,y=(240-h)/2;
  tft.drawRect(x,y,w,h,CYAN);
  if(w>90){tft.drawFastHLine(x+2,y+8,w-4,CYAN);tft.drawFastVLine(x+9,y+2,h-4,DIM);}
  if(w>175){tft.setTextColor(CYAN,TFT_BLACK);tft.drawString("INCOMING COMMS",x+18,y+14,1);}
}
}
namespace FGIntrusion {
void begin() {
  // ICE notification is no longer a user setting. Ignore legacy disabled preference.
  on=true;
  schedule(millis());
  Serial.printf("[NEURO] intrusions=%s cast=4 art=%u lines=%u interval=120-600s\n",
      on?"ON":"OFF",(unsigned)FG_INTRUSION_PORTRAITS_COUNT,(unsigned)FG_INTRUSION_LINES_COUNT);
}
bool enabled(){return on;}
void setEnabled(bool enabled) {
  on=enabled;
  Preferences prefs;
  if(prefs.begin("fg-intrusions",false)){prefs.putBool("enabled",on);prefs.end();}
  schedule(millis());
  Serial.printf("[NEURO] intrusions=%s\n",on?"ON":"OFF");
}
bool active(){return mode!=Mode::IDLE;}
void preview(){start(false,true,nullptr);}
void previewCharacter(uint8_t index){if(index<4)start(false,true,nullptr,index);}
void cancelPreview(){if(simulated && mode!=Mode::IDLE){mode=Mode::IDLE;justClosed=true;schedule(millis());}}
void previewIce(){start(true,true,"SIMULATION");}
void verifiedCapture(const char* ssid){start(true,false,ssid);}
bool takeVerifiedIceFinished(){bool v=verifiedIceFinished;verifiedIceFinished=false;return v;}
bool takeoverComplete(){if(justClosed){justClosed=false;return true;}return false;}
bool tick(TFT_eSPI& tft) {
  uint32_t now=millis();
  if(mode==Mode::IDLE) {
    if(justClosed)return true;
    if(on && (int32_t)(now-nextAt)>=0) start(false,false,nullptr);
    if(mode==Mode::IDLE) return false;
  }
  if(mode==Mode::WARNING) {
    if(!transitionAt){transitionAt=now;drawWarning(tft,true);return true;}
    if((uint32_t)(now-transitionAt)<WARNING_MS)return true;
    mode=Mode::OPEN;frame=0;transitionAt=0;
  }
  if(mode==Mode::ICE_POP) {
    if(transitionAt && (uint32_t)(now-transitionAt)<70UL) return true;
    transitionAt=now;
    // 4 steps: tiny centered square -> full 164px popup.
    iceBox(tft, 24+frame*46);
    if(++frame>=4) {mode=Mode::ICE_CRACK;frame=0;transitionAt=0;}
    return true;
  }
  if(mode==Mode::ICE_CRACK) {
    if(transitionAt && (uint32_t)(now-transitionAt)<115UL) return true;
    transitionAt=now;
    iceSequence(tft,frame);
    if(++frame>=9) { mode=Mode::ICE_HOLD; holdUntil=now+ICE_HOLD_MS; }
    return true;
  }
  if(mode==Mode::ICE_HOLD) {
    if((int32_t)(now-holdUntil)>=0) {
      mode=Mode::ICE_DISSOLVE;frame=0;transitionAt=0;
    }
    return true;
  }
  if(mode==Mode::ICE_DISSOLVE) {
    if(transitionAt && (uint32_t)(now-transitionAt)<ICE_DISSOLVE_FRAME_MS) return true;
    transitionAt=now;
    dissolveIce(tft,frame);
    if(++frame>=ICE_DISSOLVE_FRAMES) {
      verifiedIceFinished=!simulated;
      mode=Mode::IDLE;justClosed=true;schedule(now);
    }
    return true;
  }
  if(mode==Mode::OPEN || mode==Mode::CLOSE) {
    if(transitionAt && (uint32_t)(now-transitionAt)<FRAME_MS) return true;
    transitionAt=now;
    drawTransition(tft,frame,mode==Mode::OPEN);
    if(++frame>=FRAME_COUNT) {
      if(mode==Mode::OPEN) {mode=Mode::HOLD;holdUntil=now+(ice?ICE_HOLD_MS:INTRUSION_HOLD_MS);drawFull(tft);}
      else {mode=Mode::IDLE;justClosed=true;schedule(now);}
      frame=0;
    }
    return true;
  }
  if(mode==Mode::HOLD && (int32_t)(now-holdUntil)>=0) {
    if(ice && !simulated) {
      mode=Mode::HAPPY;holdUntil=now+4000UL;drawHappy(tft);
    } else {mode=Mode::CLOSE;frame=0;transitionAt=0;}
  } else if(mode==Mode::HAPPY && (int32_t)(now-holdUntil)>=0) {
    mode=Mode::CLOSE;frame=0;transitionAt=0;
  }
  return true;
}
}
