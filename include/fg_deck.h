#pragma once
#include <Arduino.h>
namespace FGDeck {
 void begin();
 const char* name();
 const char* operatorName();
 bool setOperatorName(const char* value);
 bool setName(const char* value); // UTF-8 ASCII restricted to safe 1..16 uppercase letters, digits, -_.@
 uint32_t uptimeSeconds();
 float temperatureC(); // ESP32 internal chip reading, not ambient temperature
 bool temperatureAvailable();
}
