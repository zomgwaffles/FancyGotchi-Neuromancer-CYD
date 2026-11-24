#include "fg_touch.h"
#include <SPI.h>
#include <XPT2046_Touchscreen.h>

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
  Serial.printf("[TOUCH] %s (tap=next, hold=action, long hold=exit settings)\n", ready ? "ready" : "unavailable");
  return ready;
}
Action tick() {
  if (!ready) return Action::None;
  const uint32_t now = millis();
  if ((uint32_t)(now - lastPoll) < POLL_MS) return Action::None;
  lastPoll = now;
  // IRQ may remain asserted with some CYD revisions; touched() confirms state.
  const bool pressed = touch.touched();
  if (pressed) {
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
    } else if (!holdSent && (uint32_t)(now - downAt) >= HOLD_MS) {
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
