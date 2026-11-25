#pragma once
#include <Arduino.h>
#include "fg_core.h"

// Port of the Neuromancer theme's event-queued dialogue semantics.
// Values come exclusively from passive radio counters; never creates a capture.
namespace FGBehavior {
  void begin();
  void operatorActivity();
  void iceCompleted();
  void faultCompleted(bool storage);
  void storageRecovered();
  void packetOverload();
  void update(const FGSnapshot& sample, bool presentationAllowed);
  const char* face();
  bool grinBlinkInverse();
  const char* message();
}
