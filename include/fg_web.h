#pragma once
#include <Arduino.h>
namespace FGWeb {
  bool start();
  void stop();
  void tick();
  bool active();
  const char* address();
  const char* ssid();
}
