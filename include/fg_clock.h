#pragma once
#include <Arduino.h>
namespace FGClock {
 bool set(uint8_t hour,uint8_t minute,uint8_t second);
 bool valid();
 void text(char out[9]); // null-terminated HH:MM:SS
 uint32_t secondTick();
}
