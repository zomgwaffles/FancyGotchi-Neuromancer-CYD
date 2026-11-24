#pragma once
#include <Arduino.h>
#include "fg_nmea.h"
// Optional hardware UART. Default OFF until pinout and power are verified.
#ifndef FG_GPS_UART_ENABLED
#define FG_GPS_UART_ENABLED 0
#endif
namespace FGGps {
void begin();
void tick();
FGNmea::Fix snapshot();
bool hasFreshFix();
}
