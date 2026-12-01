#include "fg_touch.h"
#include <SPI.h>
#include <XPT2046_Touchscreen.h>
#include <Preferences.h>

namespace {
constexpr uint8_t PIN_CLK = 25;
constexpr uint8_t PIN_MISO = 39;
constexpr uint8_t PIN_MOSI = 32;
constexpr uint8_t PIN_CS = 33;
constexpr uint8_t PIN_IRQ = 36;
constexpr uint32_t POLL_MS = 30;
constexpr uint32_t HOLD_MS = 900;
constexpr uint32_t LONG_HOLD_MS = 2600;
constexpr uint32_t DEBOUNCE_MS = 75;
SPIClass touchSPI(VSPI);
XPT2046_Touchscreen touch(PIN_CS, PIN_IRQ);
bool ready = false;
bool down = false;
bool holdSent = false;
bool longHoldSent = false;
uint32_t downAt = 0;
uint32_t lastPoll = 0;
uint32_t releaseAt = 0;
int16_t rx=0, ry=0;
bool haveRaw=false;
bool calibration=false;
int16_t cX1=0,cY1=0,cX2=0,cY2=0;
}
namespace FGTouch {
SPIClass& storageSPI() { return touchSPI; }
bool beginStorageBus() {
  // Detach touchscreen SPI mapping before binding this host to SD pins.
  touchSPI.end();
  pinMode(PIN_CS, OUTPUT);
  digitalWrite(PIN_CS, HIGH);
  touchSPI.begin(18,19,23,5);
  return true;
}
void endStorageBus() {
  touchSPI.end();
  pinMode(5, OUTPUT);
  digitalWrite(5, HIGH);
  touchSPI.begin(PIN_CLK,PIN_MISO,PIN_MOSI,PIN_CS);
}
bool begin() {
  pinMode(PIN_CS, OUTPUT);
  digitalWrite(PIN_CS, HIGH);
  touchSPI.begin(PIN_CLK, PIN_MISO, PIN_MOSI, PIN_CS);
  ready = touch.begin(touchSPI);
  if (ready) touch.setRotation(1);
  Preferences pref;
  if(pref.begin("fg-touchcal",true)){
    if(pref.getBool("valid",false)){
      cX1=pref.getShort("x1",0); cY1=pref.getShort("y1",0);
      cX2=pref.getShort("x2",0); cY2=pref.getShort("y2",0);
      calibration=(abs(cX2-cX1)>400 && abs(cY2-cY1)>400);
    }
    pref.end();
  }
  Serial.printf("[TOUCH] %s (tap=next, hold=action, long hold=exit settings)\n", ready ? "ready" : "unavailable");
  Serial.printf("[TOUCH] calibration=%s\n",calibration?"VALID":"MISSING");
  return ready;
}
bool rawPoint(int16_t& x,int16_t& y) { if(!haveRaw)return false; x=rx;y=ry;return true; }
bool calibrated(){return calibration;}
bool setCalibration(int16_t x1,int16_t y1,int16_t x2,int16_t y2){
  if(abs(x2-x1)<400 || abs(y2-y1)<400)return false;
  Preferences pref; if(!pref.begin("fg-touchcal",false))return false;
  pref.putShort("x1",x1);pref.putShort("y1",y1);
  pref.putShort("x2",x2);pref.putShort("y2",y2);
  pref.putBool("valid",true);pref.end();
  cX1=x1;cY1=y1;cX2=x2;cY2=y2;calibration=true;return true;
}
bool screenPoint(int16_t& x,int16_t& y){
  if(!calibration||!haveRaw)return false;
  // Calibration target centers are (30,40) and (290,200) screen pixels.
  x=(int16_t)constrain(30L + (long)(rx-cX1)*260L/(cX2-cX1),0L,319L);
  y=(int16_t)constrain(40L + (long)(ry-cY1)*160L/(cY2-cY1),0L,239L);
  return true;
}
static uint32_t holdThreshold(int16_t maxY) {
  int16_t x=0, y=0;
  if(maxY>=0 && screenPoint(x,y) && y<=maxY)
    return 600;
  return HOLD_MS;
}
Action tick(int16_t fastHeaderMaxY) {
  if (!ready) return Action::None;
  const uint32_t now = millis();
  if ((uint32_t)(now - lastPoll) < POLL_MS) return Action::None;
  lastPoll = now;
  // IRQ may remain asserted with some CYD revisions; touched() confirms state.
  const bool pressed = touch.touched();
  if (pressed) {
    TS_Point point=touch.getPoint();
    if(point.z>0){rx=point.x;ry=point.y;haveRaw=true;}
    releaseAt = 0;
    if (!down) {
      down = true;
      holdSent = false;
      longHoldSent = false;
      downAt = now;
    } else if (holdSent && !longHoldSent &&
               (uint32_t)(now - downAt) >= LONG_HOLD_MS) {
      longHoldSent = true;
      return Action::LongHold;
    } else if (!holdSent && (uint32_t)(now - downAt) >= holdThreshold(fastHeaderMaxY)) {
      holdSent = true;
      return Action::Hold;
    }
  } else if (down) {
    if (releaseAt == 0) releaseAt = now;
    if ((uint32_t)(now - releaseAt) >= DEBOUNCE_MS) {
      down = false;
      const bool tap = !holdSent && (uint32_t)(now - downAt) >= 45;
      releaseAt = 0;
      if (tap) return Action::Tap;
    }
  }
  return Action::None;
}
} // namespace FGTouch
