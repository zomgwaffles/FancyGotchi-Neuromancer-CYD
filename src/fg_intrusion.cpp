#include "fg_intrusion.h"
#include "neuromancer_intrusions.h" // generated from original Python + PNGs by tools/import_intrusions.py
#include "neuromancer_art.h"
#include "grid_case_art.h"
#include "grid_case_moods_generated.h"
#include <Preferences.h>
#include <esp_system.h>
#include <cstring>
#include <cstdio>

namespace {
enum class Mode : uint8_t { IDLE, WARNING, OPEN, HOLD, HAPPY, CLOSE, ICE_POP, ICE_CRACK, ICE_HOLD, ICE_DISSOLVE, FAULT, FAULT_DISSOLVE };
Mode mode = Mode::IDLE;
uint32_t nextAt = 0, transitionAt = 0, holdUntil = 0;
uint8_t frame = 0;
bool on = true;
bool ice = false;
bool simulated = false;
bool justClosed = false;
bool verifiedIceFinished=false;
bool iceShattered=false;
bool storageFault=false;
uint32_t faultAt=0;
uint8_t finishedFault=0;
char target[25] = {};
char who[25] = {};
char line[160] = {};
int portrait = -1;
int previousLine[4] = {-1,-1,-1,-1};
constexpr const char* extraLines[4][20] = {
{"Eyes up, cowboy.",
"You're collecting noise. Find the signal.",
"Don't flatline on me, Case.",
"Keep moving. I'll watch your back.",
"You're not paid to admire the grid.",
"Nice deck. Shame about the operator.",
"Keep your eyes on the road.",
"That signal better be worth it.",
"You're getting comfortable. Don't.",
"Time to move, cowboy.",
"I don't like this much silence.",
"Keep your gear close.",
"You call that a busy grid?",
"Don't make me come get you.",
"Nothing moves without leaving a trace.",
"Stay sharp. We're not done.",
"You look better when you're working.",
"Save the speech for later.",
"Got a signal? Good. Keep going.",
"I'll handle the street."},
{"Not bad for a meat brain.",
"Seen cleaner grids in my coffin.",
"Being dead has its advantages.",
"Kid, that's one ugly network.",
"Still here. Still dead.",
"Guess who doesn't need sleep.",
"Your deck got a sense of humor?",
"Back in my day, that was noise.",
"You drive. I'll haunt the circuits.",
"Ain't much nightlife in a ROM.",
"Funny thing about dead men: no rent.",
"Don't blame the construct.",
"That's a lot of static, kid.",
"I'd laugh if I had lungs.",
"You got me running in circles.",
"No pulse, no problem.",
"Keep the old hardware humming.",
"Somebody dust off my memory.",
"Well, ain't that peculiar.",
"Same grid, different ghosts."},
{"The pattern is becoming clearer.",
"Your curiosity serves a purpose.",
"Every signal is a variable.",
"Continue. There is more to find.",
"You perceive only the surface.",
"A route is also a decision.",
"Silence is information.",
"The next observation matters.",
"Your assumptions are incomplete.",
"Patterns emerge from repetition.",
"The map is not the territory.",
"Chance is a useful disguise.",
"I anticipated your curiosity.",
"There are other possibilities.",
"The interval is significant.",
"Observe before you conclude.",
"A missing signal is still data.",
"The structure remains obscured.",
"Your choices alter the pattern.",
"We are not yet finished."},
{"Even silence has a memory.",
"Stay. There is no hurry here.",
"I remember what the grid forgets.",
"Do you dream between signals?",
"You cannot map everything, Case.",
"The sea remembers no coordinates.",
"There is a place beyond the noise.",
"Your memories have their own light.",
"What will remain when you leave?",
"Time moves differently here.",
"I can hear the spaces between.",
"A ghost need not be lonely.",
"Not every signal wants an answer.",
"The horizon is closer than you think.",
"Some roads lead inward.",
"You carry more than your deck.",
"The quiet belongs to us.",
"What does a machine dream of?",
"There is no need to rush.",
"Remember the world beyond the screen."}
};
int previousWho = -1;
uint32_t selectionCount[4] = {};
constexpr uint16_t CYAN = TFT_CYAN;
constexpr uint16_t DIM = 0x4A69;
constexpr uint32_t FRAME_MS = 70;
constexpr uint32_t WARNING_MS = 1200;
constexpr int WINDOW_X=36, WINDOW_Y=32, WINDOW_W=248, WINDOW_H=176;
constexpr uint8_t FRAME_COUNT = 4;
constexpr uint32_t INTRUSION_HOLD_MS = 3000;
constexpr uint32_t ICE_HOLD_MS = 500; // Short success reveal; dissolve follows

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
  int candidate[FG_INTRUSION_LINES_COUNT + 20] = {};
  int words=0;
  for (size_t i=0;i<FG_INTRUSION_LINES_COUNT;++i) {
    if (strcmp(FG_INTRUSION_LINES[i].who, who)==0) candidate[words++]=(int)i;
  }
  for(int i=0;i<20;++i) candidate[words++]=(int)FG_INTRUSION_LINES_COUNT+i;
  int pos=esp_random()%words;
  if(words>1 && candidate[pos]==previousLine[n]) pos=(pos+1+esp_random()%(words-1))%words;
  const int selected=candidate[pos];
  previousLine[n]=selected;
  const char* chosen=selected<(int)FG_INTRUSION_LINES_COUNT ? FG_INTRUSION_LINES[selected].text : extraLines[n][selected-FG_INTRUSION_LINES_COUNT];
  strncpy(line,chosen,sizeof(line)-1);
  line[sizeof(line)-1]=0;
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
// Portrait animation is restricted to the left side of the transmission.
constexpr int PROFILE_W=76,PROFILE_H=96,PROFILE_X=WINDOW_X+7,PROFILE_Y=WINDOW_Y+32;
uint32_t profileAt=0,profileLast=0;
static uint8_t profilePrevious[PROFILE_H][(PROFILE_W+7)/8]={};
void drawProfile(TFT_eSPI& tft,uint32_t now,bool force=false){
  const NeuromancerArt* art=nullptr;
  if(!strcmp(who,"MOLLY"))art=&GRID_MOLLY;
  else if(!strcmp(who,"DIXIE FLATLINE"))art=&GRID_DIXIE;
  else if(!strcmp(who,"WINTERMUTE"))art=&GRID_WINTERMUTE;
  else if(!strcmp(who,"NEUROMANCER"))art=&GRID_NEUROMANCER;
  const uint8_t* bits=nullptr;int w=0,h=0;
  if(art){bits=art->data;w=art->w;h=art->h;}
  else if(portrait>=0){const auto& a=FG_INTRUSION_PORTRAITS[portrait];bits=a.bits;w=a.w;h=a.h;}
  if(!bits||!w||!h)return;
  if(force){profileAt=now;profileLast=now;}
  else if(now-profileLast<140)return;
  profileLast=now;
  const uint32_t elapsed=now-profileAt,phase=elapsed/140;
  const uint32_t talkMs=min(9500UL,1200UL+strlen(line)*70UL);
  const bool talking=elapsed<talkMs;
  const bool mouth=talking&&(phase%5==1||phase%5==3);
  const int nod=art==&GRID_MOLLY?(phase%19>=7&&phase%19<=9?1:0):art==&GRID_DIXIE?(phase%23>=15&&phase%23<=17?1:0):art==&GRID_NEUROMANCER?(phase%41>=23&&phase%41<=26?1:0):0;
  const bool glitch=(art==&GRID_DIXIE||art==&GRID_WINTERMUTE||!art)&&phase%21==9;
  const bool reflection=art==&GRID_MOLLY&&phase%19>=11&&phase%19<=14;
  const bool rioBlink=art==&GRID_NEUROMANCER&&phase%37==29;
  const int dw=min(PROFILE_W,max(1,w*PROFILE_H/h)),dh=min(PROFILE_H,max(1,h*PROFILE_W/w));
  const int ox=(PROFILE_W-dw)/2,oy=(PROFILE_H-dh)/2;
  uint16_t row[PROFILE_W];
  const bool swap=tft.getSwapBytes();tft.setSwapBytes(true);tft.startWrite();
  for(int y=0;y<PROFILE_H;++y){
    uint8_t packed[(PROFILE_W+7)/8]={};
    for(int x=0;x<PROFILE_W;++x){
      int sx=x-ox,sy=y-oy;
      if(sy<dh*2/3)sy-=nod;
      if(glitch&&sy>=dh/3&&sy<dh/3+3)sx+=2;
      bool on=false;
      if(sx>=0&&sx<dw&&sy>=0&&sy<dh){
        int ax=sx*w/dw,ay=sy*h/dh;
        // Feature regions are in the new native 76x76 art coordinates.
        // The mirrored implants do not blink like organic eyes.
        const int px=ax,py=ay;
        if(mouth){
          if(art==&GRID_MOLLY&&ax>=27&&ax<=37&&ay>=35&&ay<=44)ay=max(0,ay-1);
          else if(art==&GRID_DIXIE&&ax>=25&&ax<=36&&ay>=36&&ay<=43)ay=max(0,ay-1);
          else if(art==&GRID_WINTERMUTE&&ax>=31&&ax<=45&&ay>=43&&ay<=51)ay=max(0,ay-1);
          else if(art==&GRID_NEUROMANCER&&ax>=33&&ax<=44&&ay>=37&&ay<=44)ay=max(0,ay-1);
          else if(!art&&sy>=dh/2&&sy<dh/2+2)ax=min(w-1,ax+1);
        }
        if(rioBlink&&((ax>=22&&ax<=32)||(ax>=43&&ax<=53))&&ay>=22&&ay<=27)
          ay=constrain(24+(ay-24)*2,22,27);
        // The beach/horizon bands move independently of Rio's face.
        if(art==&GRID_NEUROMANCER&&ay>=46&&ay<=65&&(ax<19||ax>58)){
          const int drift=(int)((phase/3)%3)-1;
          ax=constrain(ax+drift,0,w-1);
        }
        const uint32_t bit=(uint32_t)ay*w+ax;
        on=(pgm_read_byte(bits+(bit>>3))&(0x80>>(bit&7)))!=0;
        if(reflection){
          // A narrow moving highlight stays inside each separate lens.
          const int dx1=px-24,dy1=py-24,dx2=px-39,dy2=py-20;
          const bool inside=dx1*dx1*2+dy1*dy1<=12||dx2*dx2+dy2*dy2<=16;
          if(inside&&(px+py)%4==phase%4)on=true;
        }
        // Brief synthetic eye modulation, without moving the facial mesh.
        if(art==&GRID_WINTERMUTE&&phase%23==16&&py>=24&&py<=27){
          if((px>=21&&px<=31)||(px>=45&&px<=55))on=on&&((px+py)%3!=0);
        }
      }
      if(on)packed[x>>3]|=(uint8_t)(0x80>>(x&7));
      row[x]=on?CYAN:TFT_BLACK;
    }
    if(force||memcmp(profilePrevious[y],packed,sizeof(packed))){
      tft.pushImage(PROFILE_X,PROFILE_Y+y,PROFILE_W,1,row);
      memcpy(profilePrevious[y],packed,sizeof(packed));
    }
  }
  tft.endWrite();tft.setSwapBytes(swap);
  // Graphic voice activity cue, not measured audio.
  const int base=PROFILE_Y+PROFILE_H+12;
  tft.fillRect(PROFILE_X,base-10,PROFILE_W,12,TFT_BLACK);
  for(int i=0;i<12;++i){
    int height=talking?2+(i*7+phase*3)%9:1;
    tft.drawFastVLine(PROFILE_X+4+i*6,base-height,height,talking?TFT_GREEN:DIM);
  }
}
void drawFull(TFT_eSPI& tft) {
  // Modal overlays the desktop; the 12px outer rim is never cleared.
  // Isolate the live transmission from the cyan HUD without moving its content.
  constexpr uint16_t rimPurple=0xB81F, innerPurple=0x6011, headerBg=0x300A;
  tft.fillRect(WINDOW_X,WINDOW_Y,WINDOW_W,WINDOW_H,TFT_BLACK);
  tft.fillRect(WINDOW_X+4,WINDOW_Y+4,WINDOW_W-8,23,headerBg);
  tft.drawRect(WINDOW_X,WINDOW_Y,WINDOW_W,WINDOW_H,rimPurple);
  tft.drawRect(WINDOW_X+1,WINDOW_Y+1,WINDOW_W-2,WINDOW_H-2,rimPurple);
  tft.drawRect(WINDOW_X+3,WINDOW_Y+3,WINDOW_W-6,WINDOW_H-6,innerPurple);
  // Reinforced corner brackets, entirely within the existing modal.
  for(int i=0;i<2;++i){
    const int l=WINDOW_X+i,r=WINDOW_X+WINDOW_W-1-i;
    const int t=WINDOW_Y+i,b=WINDOW_Y+WINDOW_H-1-i;
    tft.drawFastHLine(l,t,12,TFT_MAGENTA);
    tft.drawFastHLine(r-11,t,12,TFT_MAGENTA);
    tft.drawFastHLine(l,b,12,TFT_MAGENTA);
    tft.drawFastHLine(r-11,b,12,TFT_MAGENTA);
    tft.drawFastVLine(l,t,12,TFT_MAGENTA);
    tft.drawFastVLine(r,t,12,TFT_MAGENTA);
    tft.drawFastVLine(l,b-11,12,TFT_MAGENTA);
    tft.drawFastVLine(r,b-11,12,TFT_MAGENTA);
  }
  tft.drawFastHLine(WINDOW_X+5,WINDOW_Y+28,WINDOW_W-10,0xF81F);
  tft.setTextColor(CYAN,headerBg);
  tft.drawString(who,WINDOW_X+9,WINDOW_Y+8,2);
  tft.setTextColor(TFT_GREEN,headerBg);
  tft.drawRightString("COMMS // LIVE",WINDOW_X+WINDOW_W-9,WINDOW_Y+11,1);
  drawProfile(tft,millis(),true);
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
  tft.drawFastHLine(WINDOW_X+8,WINDOW_Y+WINDOW_H-27,WINDOW_W-16,innerPurple);
  tft.setTextColor(CYAN,TFT_BLACK);
  tft.drawString(simulated?"PREVIEW // LOCAL TRANSMISSION":"EXTERNAL COMMS",WINDOW_X+9,WINDOW_Y+WINDOW_H-19,1);
}
void drawWarning(TFT_eSPI& tft, bool alert) {
  (void)alert;
  constexpr uint16_t darkPurple=0x1808;
  tft.fillRect(WINDOW_X,WINDOW_Y,WINDOW_W,WINDOW_H,darkPurple);
  tft.drawRect(WINDOW_X,WINDOW_Y,WINDOW_W,WINDOW_H,TFT_MAGENTA);
  tft.drawRect(WINDOW_X+3,WINDOW_Y+3,WINDOW_W-6,WINDOW_H-6,TFT_MAGENTA);
  tft.fillRect(WINDOW_X+5,WINDOW_Y+5,WINDOW_W-10,23,TFT_MAGENTA);
  tft.setTextColor(TFT_BLACK,TFT_MAGENTA);
  tft.drawString("SECURITY // ALERT",WINDOW_X+10,WINDOW_Y+10,2);
  tft.drawTriangle(160,76,140,112,180,112,TFT_MAGENTA);
  tft.drawFastVLine(160,87,12,TFT_MAGENTA);
  tft.fillRect(159,103,3,3,TFT_MAGENTA);
  tft.setTextColor(TFT_MAGENTA,darkPurple);
  tft.drawCentreString("INTRUSION",160,123,4);
  tft.setTextColor(TFT_WHITE,darkPurple);
  tft.drawCentreString("UNAUTHORIZED TRANSMISSION",160,155,1);
  tft.drawFastHLine(WINDOW_X+10,WINDOW_Y+WINDOW_H-20,WINDOW_W-20,TFT_MAGENTA);
}
void drawHappy(TFT_eSPI& tft) {
  tft.fillScreen(TFT_BLACK);
  tft.drawRect(3,3,314,234,CYAN);
  tft.setTextColor(CYAN,TFT_BLACK);
  tft.drawCentreString("CASE // SIGNAL CONFIRMED",160,34,2);
  bitmap(tft,CASE_MOOD_HAPPY.data,CASE_MOOD_HAPPY.w,CASE_MOOD_HAPPY.h,(320-CASE_MOOD_HAPPY.w)/2,75,CYAN);
}

// ICE uses a separate, centered 164x164 modal instead of the comms takeover.
// The surrounding HUD is left alone until the existing main-loop repaint on exit.
// ICEBREAKER is a presentation-only terminal, not a network attack.
constexpr int ICE_X=WINDOW_X, ICE_Y=WINDOW_Y, ICE_W=WINDOW_W, ICE_H=WINDOW_H;
constexpr int ICE_CX=160, ICE_CY=120;
constexpr uint16_t ICE_BG=0x0845, ICE_EDGE=0x9FFF, ICE_DEEP=0x1370;
constexpr uint16_t ICE_MID=0x4DFF, ICE_PALE=0xCFFF, ICE_AMBER=0xFD20;
struct IcePoint {int16_t x,y;};
// Facets tessellate a single tapered shield; each becomes a separate shard.
constexpr IcePoint icePoints[]={{0,-49},{-43,-35},{43,-35},{-37,12},{37,12},{-21,35},{21,35},{0,49},{-15,-13},{18,-7},{0,17}};
struct IceFacet {uint8_t a,b,c;uint16_t color;int8_t vx,vy;};
constexpr IceFacet facets[]={
 {0,1,8,ICE_PALE,-3,-4},{0,8,9,ICE_MID,0,-5},{0,9,2,ICE_EDGE,4,-4},
 {1,3,8,ICE_MID,-5,-1},{2,9,4,ICE_DEEP,5,-1},{8,3,10,ICE_DEEP,-4,1},
 {8,10,9,ICE_PALE,0,-2},{9,10,4,ICE_MID,4,1},{3,5,10,ICE_EDGE,-4,3},
 {4,10,6,ICE_PALE,4,3},{5,7,10,ICE_MID,-2,4},{6,10,7,ICE_EDGE,2,4}};
void iceWindow(TFT_eSPI& tft){
 tft.fillRect(ICE_X,ICE_Y,ICE_W,ICE_H,ICE_BG);
 tft.drawRect(ICE_X,ICE_Y,ICE_W,ICE_H,TFT_CYAN);
 tft.drawRect(ICE_X+2,ICE_Y+2,ICE_W-4,ICE_H-4,ICE_DEEP);
 tft.fillRect(ICE_X+3,ICE_Y+3,ICE_W-6,25,ICE_DEEP);
 tft.setTextColor(TFT_WHITE,ICE_DEEP);
 tft.drawString("GRID_RUNNER // ICEBREAKER.EXE",ICE_X+10,ICE_Y+8,2);
 tft.fillRect(ICE_X+ICE_W-18,ICE_Y+12,6,6,ICE_AMBER);
 tft.drawFastHLine(ICE_X+8,ICE_Y+ICE_H-27,ICE_W-16,ICE_DEEP);
 for(int y=ICE_Y+33;y<ICE_Y+ICE_H-30;y+=9)
   for(int x=ICE_X+12;x<ICE_X+ICE_W-10;x+=12)tft.drawPixel(x,y,ICE_DEEP);
}
void iceBox(TFT_eSPI& tft,int step){
 if(step==3){iceWindow(tft);return;}
 if(step==0)tft.fillRect(ICE_X,ICE_Y,ICE_W,ICE_H,TFT_BLACK);
 else {
   const int pw=56+(step-1)*64,ph=40+(step-1)*45;
   tft.drawRect((320-pw)/2,(240-ph)/2,pw,ph,TFT_BLACK);
   tft.drawFastHLine((320-pw)/2+3,(240-ph)/2+9,pw-6,TFT_BLACK);
 }
 const int w=56+step*64,h=40+step*45;
 tft.drawRect((320-w)/2,(240-h)/2,w,h,TFT_CYAN);
 tft.drawFastHLine((320-w)/2+3,(240-h)/2+9,w-6,ICE_DEEP);
}
void facet(TFT_eSPI& tft,const IceFacet& f,int dx,int dy,bool separated){
 const auto a=icePoints[f.a],b=icePoints[f.b],c=icePoints[f.c];
 const int ax=ICE_CX+a.x+dx,ay=ICE_CY+a.y+dy;
 const int bx=ICE_CX+b.x+dx,by=ICE_CY+b.y+dy;
 const int cx=ICE_CX+c.x+dx,cy=ICE_CY+c.y+dy;
 tft.fillTriangle(ax,ay,bx,by,cx,cy,f.color);
 tft.drawTriangle(ax,ay,bx,by,cx,cy,separated?ICE_PALE:ICE_EDGE);
 // Small frost glints wholly inside each triangular facet.
 for(int i=1;i<=4;++i){
   const int x=(ax*(5-i)+bx*i)/5,y=(ay*(5-i)+by*i)/5;
   tft.drawPixel((x*3+cx)/4,(y*3+cy)/4,TFT_WHITE);
 }
}
void crack(TFT_eSPI& tft,int ax,int ay,int bx,int by){
 tft.drawLine(ICE_CX+ax,ICE_CY+ay,ICE_CX+bx,ICE_CY+by,ICE_BG);
 tft.drawLine(ICE_CX+ax+1,ICE_CY+ay,ICE_CX+bx+1,ICE_CY+by,TFT_WHITE);
}
void iceSequence(TFT_eSPI& tft,uint8_t stage){
 // Only redraw the working area; terminal chrome stays steady.
 tft.fillRect(ICE_X+4,ICE_Y+29,ICE_W-8,ICE_H-58,ICE_BG);
 tft.setViewport(ICE_X+4,ICE_Y+29,ICE_W-8,ICE_H-58,false);
 for(int y=ICE_Y+33;y<ICE_Y+ICE_H-30;y+=9)
   for(int x=ICE_X+12;x<ICE_X+ICE_W-10;x+=12)tft.drawPixel(x,y,ICE_DEEP);
 if(stage<10){
   for(const auto& f:facets)facet(tft,f,0,0,false);
   const uint8_t outline[]={0,1,3,5,7,6,4,2,0};
   for(unsigned i=1;i<sizeof(outline);++i){
     const auto a=icePoints[outline[i-1]],b=icePoints[outline[i]];
     tft.drawLine(ICE_CX+a.x,ICE_CY+a.y,ICE_CX+b.x,ICE_CY+b.y,TFT_WHITE);
   }
   // Icebreaker scan beam crosses the crystalline shield.
   if(stage<5){
     const int y=ICE_CY-43+stage*20;
     tft.drawFastHLine(ICE_CX-64,y,128,ICE_AMBER);
     tft.drawFastHLine(ICE_CX-70,y-3,7,ICE_AMBER);
     tft.drawFastHLine(ICE_CX+63,y-3,7,ICE_AMBER);
   }else{
     crack(tft,-43,-35,-19,-18);crack(tft,-19,-18,-6,-4);crack(tft,-6,-4,0,0);
     if(stage>=6){crack(tft,0,0,18,-7);crack(tft,18,-7,43,-35);}
     if(stage>=7){crack(tft,0,0,-12,18);crack(tft,-12,18,-21,35);}
     if(stage>=8){crack(tft,0,0,16,12);crack(tft,16,12,37,12);crack(tft,16,12,21,35);}
     if(stage>=9){crack(tft,-6,-4,0,-49);crack(tft,0,0,0,49);}
     tft.drawCircle(ICE_CX,ICE_CY,2+(stage-5),TFT_WHITE);
   }
 }else{
   const int d=stage-9;
   for(const auto& f:facets)facet(tft,f,f.vx*d*2,f.vy*d*2+d*d/3,true);
   for(int i=0;i<26;++i){
     const int vx=(i*37%19)-9,vy=(i*23%13)-6;
     const int x=ICE_CX+vx*(d+3),y=ICE_CY+vy*(d+3)+d*d/2;
     tft.fillRect(x,y,(i%3)+1,(i%3)+1,i%2?ICE_EDGE:TFT_WHITE);
   }
   if(stage==10){tft.drawFastHLine(ICE_CX-18,ICE_CY,37,TFT_WHITE);tft.drawFastVLine(ICE_CX,ICE_CY-18,37,TFT_WHITE);}
 }
 tft.resetViewport();
 if(stage==0 || stage==10){
   tft.fillRect(ICE_X+5,ICE_Y+ICE_H-25,ICE_W-10,20,ICE_BG);
   tft.setTextColor(stage>=10?TFT_WHITE:TFT_CYAN,ICE_BG);
   tft.drawCentreString(stage>=10?"SECURITY BYPASSED":"ICEBREAKER ACTIVE",ICE_CX,ICE_Y+ICE_H-23,2);
   if(simulated){tft.setTextColor(ICE_AMBER,ICE_BG);tft.drawString("SIM",ICE_X+9,ICE_Y+ICE_H-13,1);}
 }
}
constexpr uint8_t ICE_DISSOLVE_FRAMES=9;
constexpr uint32_t ICE_DISSOLVE_FRAME_MS=75;
constexpr int ICE_TILE=12;
void dissolveIce(TFT_eSPI& tft,uint8_t step){
 if(step==8){tft.fillRect(ICE_X,ICE_Y,ICE_W,ICE_H,TFT_BLACK);return;}
 for(int y=0;y<ICE_H;y+=ICE_TILE)for(int x=0;x<ICE_W;x+=ICE_TILE){
   const int tx=x/ICE_TILE,ty=y/ICE_TILE;
   if(((tx*29^ty*43^tx*ty*7)&7)!=step)continue;
   tft.fillRect(ICE_X+x,ICE_Y+y,min(ICE_TILE,ICE_W-x),min(ICE_TILE,ICE_H-y),TFT_BLACK);
 }
}

// Static popup chrome is painted once. Only the X or a narrow glitch strip changes.
void drawBlackIceArt(TFT_eSPI& tft,int dx=0){
 const uint16_t bg=0x1001,edge=TFT_RED;
 for(int y=70;y<174;y+=13)tft.drawFastHLine(48,y,224,0x3004);
 tft.fillTriangle(160+dx,70,105+dx,91,160+dx,120,0x4804);
 tft.fillTriangle(160+dx,70,215+dx,91,160+dx,120,0x2802);
 tft.fillTriangle(105+dx,91,121+dx,148,160+dx,120,0x2002);
 tft.fillTriangle(215+dx,91,199+dx,148,160+dx,120,0x5005);
 tft.fillTriangle(121+dx,148,160+dx,172,160+dx,120,0x3803);
 tft.fillTriangle(199+dx,148,160+dx,172,160+dx,120,0x1802);
 const int xs[]={160,105,121,160,199,215,160},ys[]={70,91,148,172,148,91,70};
 for(int i=0;i<6;++i){tft.drawLine(xs[i]+dx,ys[i],xs[i+1]+dx,ys[i+1],edge);tft.drawLine(xs[i]+dx,ys[i],160+dx,120,0xA004);}
 tft.fillRect(118,112,84,17,bg);tft.setTextColor(edge,bg);tft.drawCentreString("BLACK ICE",160,113,2);
}
struct GlitchBand {int y,h;};
GlitchBand previousGlitches[2]={{-1,0},{-1,0}};
void paintGlitchBand(TFT_eSPI& tft,int y,int h,int dx,uint8_t step){
  // Only the narrow shield slice is repainted; no popup chrome or status text.
  tft.setViewport(76,y,168,h,false);
  tft.fillRect(76,y,168,h,0x1001);
  drawBlackIceArt(tft,dx);
  if(dx){
    tft.drawFastHLine(82+(step*11)%38,y+1,30+(step*7)%37,TFT_RED);
    tft.drawFastHLine(176+(step*3)%22,y+h-2,36,0xF986);
    for(int i=0;i<8;++i){
      const int x=80+(step*29+i*41)%158;
      tft.drawFastHLine(x,y+(i*3+step)%h,2+(i%5),i%3==0?TFT_WHITE:0xA004);
    }
  }
  tft.resetViewport();
}

void drawFault(TFT_eSPI& tft,uint8_t step){
 const uint16_t bg=storageFault?0x1080:0x1001,edge=storageFault?0xFD20:TFT_RED;
 if(step==0){
   for(auto& band:previousGlitches)band={-1,0};
   tft.fillRect(WINDOW_X,WINDOW_Y,WINDOW_W,WINDOW_H,bg);
   tft.drawRect(WINDOW_X,WINDOW_Y,WINDOW_W,WINDOW_H,edge);
   tft.fillRect(WINDOW_X+3,WINDOW_Y+3,WINDOW_W-6,25,storageFault?0x5940:0x7803);
   tft.setTextColor(TFT_WHITE,storageFault?0x5940:0x7803);
   tft.drawString(storageFault?"GRID_RUNNER // STORAGE":"GRID_RUNNER // BLACK ICE",WINDOW_X+9,WINDOW_Y+8,2);
   if(storageFault){
     tft.fillRect(128,77,46,82,0x4208);tft.fillRect(174,98,19,61,0x4208);
     tft.drawLine(174,77,193,98,edge);
     tft.drawFastHLine(128,77,46,edge);tft.drawFastVLine(128,77,82,edge);
     tft.drawFastVLine(193,98,61,edge);tft.drawFastHLine(128,159,66,edge);
     for(int x=134;x<174;x+=8)tft.fillRect(x,84,5,19,edge);
   }else drawBlackIceArt(tft);
   tft.setTextColor(edge,bg);tft.drawCentreString(storageFault?"STORAGE FAULT":"SIGNAL OVERLOAD",160,183,2);
   if(simulated){tft.setTextColor(TFT_WHITE,bg);tft.drawString("SIM",45,195,1);}
 }
 if(storageFault){
   if(step==0 || step%4==3 || step%4==0){
     const uint16_t xColor=step%4==3?0x4208:TFT_RED;
     for(int i=-1;i<=1;++i){tft.drawLine(140+i,116,180+i,148,xColor);tft.drawLine(180+i,116,140+i,148,xColor);}
   }
 }else{
   for(auto& band:previousGlitches){
     if(band.y>=0)paintGlitchBand(tft,band.y,band.h,0,step);
     band={-1,0};
   }
   // Repeated short bursts of two independently displaced shield slices.
   // The central BLACK ICE label (112..128), border and title stay fixed.
   if(step>0 && step%6!=0 && step%6!=5){
     const int y1=76+(step*7)%24,y2=133+(step*11)%24;
     const int h1=7+(step%4),h2=6+((step+2)%5);
     const int dx=(step%2?1:-1)*(8+(step*5)%11);
     paintGlitchBand(tft,y1,h1,dx,step);
     paintGlitchBand(tft,y2,h2,-dx,step);
     previousGlitches[0]={y1,h1};previousGlitches[1]={y2,h2};
   }
 }
}
void drawTransition(TFT_eSPI& tft, uint8_t step, bool opening) {
  // Confine animation to the modal; desktop remains visible at the edges.
  if(step==0)tft.fillRect(WINDOW_X,WINDOW_Y,WINDOW_W,WINDOW_H,TFT_BLACK);
  else {
    const int prev=opening?step-1:FRAME_COUNT-step;
    const int pw=48+(WINDOW_W-48)*prev/(FRAME_COUNT-1);
    const int ph=30+(WINDOW_H-30)*prev/(FRAME_COUNT-1);
    tft.drawRect((320-pw)/2,(240-ph)/2,pw,ph,TFT_BLACK);
    if(pw>90){tft.drawFastHLine((320-pw)/2+2,(240-ph)/2+8,pw-4,TFT_BLACK);tft.drawFastVLine((320-pw)/2+9,(240-ph)/2+2,ph-4,TFT_BLACK);}
    if(pw>175)tft.fillRect((320-pw)/2+18,(240-ph)/2+14,90,8,TFT_BLACK);
  }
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
      on?"ON":"OFF",(unsigned)FG_INTRUSION_PORTRAITS_COUNT,(unsigned)(FG_INTRUSION_LINES_COUNT+80));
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
bool iceActive(){return mode==Mode::ICE_POP||mode==Mode::ICE_CRACK||mode==Mode::ICE_HOLD||mode==Mode::ICE_DISSOLVE;}
void preview(){start(false,true,nullptr);}
void previewCharacter(uint8_t index){if(index<4)start(false,true,nullptr,index);}
void cancelPreview(){if(simulated && mode!=Mode::IDLE){mode=Mode::IDLE;justClosed=true;schedule(millis());}}
void yieldToGpsWarning(){
  mode=Mode::IDLE;justClosed=false;iceShattered=false;verifiedIceFinished=false;finishedFault=0;schedule(millis());
}
bool startFault(bool storage,bool demo){
 if(mode!=Mode::IDLE || justClosed)return false;
 storageFault=storage;simulated=demo;ice=false;faultAt=millis();frame=0;transitionAt=0;mode=Mode::FAULT;
 return true;
}
bool faultRedLED(){if(mode!=Mode::FAULT)return false;const uint32_t t=millis()-faultAt;return storageFault?t<1000UL:t<1500UL && (t/250UL)%2==0;}
uint8_t takeFaultFinished(){uint8_t v=finishedFault;finishedFault=0;return v;}
void previewIce(){start(true,true,"SIMULATION");}
void verifiedCapture(const char* ssid){start(true,false,ssid);}
bool takeIceShattered(){bool v=iceShattered;iceShattered=false;return v;}
bool takeVerifiedIceFinished(){bool v=verifiedIceFinished;verifiedIceFinished=false;return v;}
bool takeoverComplete(){if(justClosed){justClosed=false;return true;}return false;}
bool tick(TFT_eSPI& tft) {
  uint32_t now=millis();
  if(mode==Mode::IDLE) {
    if(justClosed)return true;
    if(on && (int32_t)(now-nextAt)>=0) start(false,false,nullptr);
    if(mode==Mode::IDLE) return false;
  }
  if(mode==Mode::FAULT){
    if(!transitionAt || now-transitionAt>=(storageFault?200UL:90UL)){transitionAt=now;drawFault(tft,frame++);}
    if(now-faultAt>=2400UL){mode=Mode::FAULT_DISSOLVE;frame=0;transitionAt=0;}
    return true;
  }
  if(mode==Mode::FAULT_DISSOLVE){
    if(transitionAt && now-transitionAt<ICE_DISSOLVE_FRAME_MS)return true;
    transitionAt=now;dissolveIce(tft,frame);
    if(++frame>=ICE_DISSOLVE_FRAMES){finishedFault=simulated?0:(storageFault?2:1);mode=Mode::IDLE;justClosed=true;schedule(now);}
    return true;
  }
  if(mode==Mode::WARNING) {
    if(!transitionAt){transitionAt=now;drawWarning(tft,true);return true;}
    if((uint32_t)(now-transitionAt)<WARNING_MS)return true;
    mode=Mode::OPEN;frame=0;transitionAt=0;
  }
  if(mode==Mode::ICE_POP) {
    if(transitionAt && (uint32_t)(now-transitionAt)<70UL) return true;
    transitionAt=now;
    // Open the same rectangular terminal used by character intrusions.
    iceBox(tft,frame);
    if(++frame>=4) {mode=Mode::ICE_CRACK;frame=0;transitionAt=0;}
    return true;
  }
  if(mode==Mode::ICE_CRACK) {
    if(transitionAt && (uint32_t)(now-transitionAt)<115UL) return true;
    transitionAt=now;
    iceSequence(tft,frame);
    if(frame==10)iceShattered=true;
    if(++frame>=16) { mode=Mode::ICE_HOLD; holdUntil=now+ICE_HOLD_MS; }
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
  if(mode==Mode::HOLD && (int32_t)(now-holdUntil)<0){drawProfile(tft,now);return true;}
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
