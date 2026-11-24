#include "fg_keyboard.h"
#include "fg_deck.h"
#include <cstring>

namespace {
constexpr uint16_t BG=TFT_BLACK, CYAN=TFT_CYAN, WHITE=TFT_WHITE;
constexpr uint16_t DIM=0x4A69;
constexpr uint8_t MAX_LEN=16;
constexpr char KEYS[4][11]={"ABCDEFGHIJ","KLMNOPQRST","UVWXYZ0123","456789-_.@"};
bool opened=false;
bool editingOperator=false;
uint8_t calStage=0; // 0 calibrated or unneeded, 1 upper-left, 2 lower-right
int16_t calX=0,calY=0;
char input[MAX_LEN+1]={};
uint8_t length=0;
bool dirty=false;

void keyButton(TFT_eSPI& d,int x,int y,int w,int h,const char* label,bool accent=false){
 d.drawRect(x,y,w,h,accent?WHITE:DIM);
 d.setTextColor(accent?WHITE:CYAN,BG);
 d.drawCentreString(label,x+w/2,y+(h-16)/2,2);
}
void drawEditor(TFT_eSPI& d){
 d.fillScreen(BG);d.drawRect(3,3,314,234,CYAN);d.drawFastHLine(4,26,312,CYAN);
 d.setTextColor(CYAN,BG);d.drawString(editingOperator?"NEUROMANCER // OPERATOR":"NEUROMANCER // DECK",9,8,2);
 d.setTextColor(WHITE,BG);d.drawRect(9,32,302,31,CYAN);
 d.drawString(input,16,39,2);
 char n[9];snprintf(n,sizeof(n),"%u/16",(unsigned)length);
 d.setTextColor(DIM,BG);d.drawRightString(n,302,41,1);
 for(int row=0;row<4;row++)for(int col=0;col<10;col++){
   char c[2]={KEYS[row][col],0};
   keyButton(d,9+col*30,68+row*31,28,28,c);
 }
 keyButton(d,9,198,71,33,"BACK");
 keyButton(d,86,198,71,33,"CLEAR");
 keyButton(d,163,198,71,33,"CANCEL");
 keyButton(d,240,198,71,33,"SAVE",true);
}
void drawCalibration(TFT_eSPI& d){
 d.fillScreen(BG);d.drawRect(3,3,314,234,CYAN);
 d.setTextColor(CYAN,BG);
 d.drawCentreString("TOUCH CALIBRATION",160,10,2);
 d.setTextColor(WHITE,BG);
 d.drawCentreString(calStage==1?"TAP UPPER-LEFT CROSS":"TAP LOWER-RIGHT CROSS",160,107,2);
 int x=calStage==1?30:290,y=calStage==1?40:200;
 d.drawFastHLine(x-9,y,19,CYAN);d.drawFastVLine(x,y-9,19,CYAN);
}
}
namespace FGKeyboard {
void open(bool editOperator){
 editingOperator=editOperator;
 snprintf(input,sizeof(input),"%s",editingOperator?FGDeck::operatorName():FGDeck::name());
 length=(uint8_t)strlen(input);opened=true;
 calStage=FGTouch::calibrated()?0:1;dirty=true;
 Serial.println("[KEYBOARD] open");
}
bool active(){return opened;}
bool cancel(){if(!opened)return false;opened=false;Serial.println("[KEYBOARD] long-hold cancel");return true;}
void redraw(){dirty=true;}
void draw(TFT_eSPI& d){if(!opened||!dirty)return;dirty=false;if(calStage)drawCalibration(d);else drawEditor(d);}
bool handleTap(TFT_eSPI& d){
 if(!opened)return false;
 int16_t x,y;
 if(calStage){
   if(!FGTouch::rawPoint(x,y))return false;
   if(calStage==1){calX=x;calY=y;calStage=2;dirty=true;draw(d);return false;}
   if(!FGTouch::setCalibration(calX,calY,x,y)){
     calStage=1;Serial.println("[KEYBOARD] calibration rejected; retry");
   }else{calStage=0;Serial.println("[KEYBOARD] calibrated");}
   dirty=true;draw(d);return false;
 }
 if(!FGTouch::screenPoint(x,y))return false;
 // Four rows of ten 28px keys; 2px horizontal gutters.
 if(y>=68 && y<189 && x>=9 && x<309){
   const int row=(y-68)/31, col=(x-9)/30;
   if(row<4 && col<10 && (y-68)%31<28 && (x-9)%30<28 && length<MAX_LEN){
     input[length++]=KEYS[row][col];input[length]=0;dirty=true;
   }
 }else if(y>=198 && y<231){
   if(x>=9 && x<80){if(length){input[--length]=0;dirty=true;}}
   else if(x>=86 && x<157){length=0;input[0]=0;dirty=true;}
   else if(x>=163 && x<234){opened=false;Serial.println("[KEYBOARD] cancel");return true;}
   else if(x>=240 && x<311){
     if(length && (editingOperator?FGDeck::setOperatorName(input):FGDeck::setName(input))){
       opened=false;Serial.printf("[KEYBOARD] saved=%s\n",input);return true;
     }
     Serial.println("[KEYBOARD] save rejected; name must be nonempty");
   }
 }
 draw(d);return false;
}
}
