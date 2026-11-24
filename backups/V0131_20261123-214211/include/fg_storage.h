#pragma once
#include <Arduino.h>
#include "fg_core.h"
struct FGStorageStats {
  bool present = false;
  bool enabled = false;
  uint32_t saved = 0;
  uint32_t errors = 0;
  uint32_t truncated = 0;
  uint32_t droppedWhileOff = 0;
};
namespace FGStorage {
  void begin(bool enabled);
  void setEnabled(bool enabled);
  bool enabled();
  void tick();
  FGStorageStats snapshot();
}
