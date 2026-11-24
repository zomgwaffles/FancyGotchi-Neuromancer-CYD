#pragma once
#include <Arduino.h>
#include <TFT_eSPI.h>
namespace FGIntrusion {
  void begin();
  bool active();
  bool enabled();
  void setEnabled(bool on);
  void preview();     // Long hold on SYSTEM plugin: example character transmission
  void previewIce();  // Long hold on CAPTURES plugin: clearly marked simulation
  // Returns true while taking over the screen or when closing finishes.
  bool tick(TFT_eSPI& tft);
  bool takeoverComplete(); // true once after close, for base UI repaint
  // Reserved for future verified-capture callback. Not called by EAPOL observer.
  void verifiedCapture(const char* ssid);
}
