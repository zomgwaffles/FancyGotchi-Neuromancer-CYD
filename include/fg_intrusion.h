#pragma once
#include <Arduino.h>
#include <TFT_eSPI.h>
namespace FGIntrusion {
  void begin();
  bool active();
  bool enabled();
  void setEnabled(bool on);
  void preview();     // Long hold on SYSTEM plugin: example character transmission
  void previewCharacter(uint8_t index);
  void cancelPreview();
  void yieldToGpsWarning();
  void previewIce();  // Long hold on CAPTURES plugin: clearly marked simulation
  // Returns true while taking over the screen or when closing finishes.
  bool tick(TFT_eSPI& tft);
  bool startFault(bool storage,bool demo);
  bool faultRedLED();
  uint8_t takeFaultFinished();
  bool iceActive(); // any ICEBREAKER animation phase
  bool takeIceShattered(); // real or simulated shatter, for synchronized LED
  bool takeVerifiedIceFinished();
  bool takeoverComplete(); // true once after close, for base UI repaint
  // Called only after a complete four-message EAPOL-Key exchange is persisted.
  void verifiedCapture(const char* ssid);
}
