#pragma once
#include <Arduino.h>
#include <TFT_eSPI.h>
#include "fg_touch.h"
namespace FGKeyboard {
  void open(bool editOperator=false);
  bool active();
  bool cancel();
  void draw(TFT_eSPI& tft);
  void redraw();
  // Returns true when editor closed. Call with FGTouch::Tap only.
  bool handleTap(TFT_eSPI& tft);
}
