#pragma once
#include <Arduino.h>
#include "fg_core.h"
struct FGStorageStats {
  bool present = false;
  bool enabled = false;
  bool blocked = false;
  bool fault = false;
  uint32_t saved = 0;
  uint32_t errors = 0;
  uint32_t attempts = 0;
  uint32_t retries = 0;
  uint32_t truncated = 0;
  uint32_t droppedWhileOff = 0;
  uint32_t filteredByScope = 0;
};
namespace FGStorage {
  void begin(bool enabled);
  void setEnabled(bool enabled);
  void setGpsLoggingAllowed(bool allowed);
  bool enabled();
  void tick();
  FGStorageStats snapshot();
}
