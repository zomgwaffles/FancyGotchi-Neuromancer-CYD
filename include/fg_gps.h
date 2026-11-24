#pragma once
#include <Arduino.h>
#include "fg_nmea.h"
// Optional hardware UART. Verified NEO-6M on GPIO35 at 9600 baud.
#ifndef FG_GPS_UART_ENABLED
#define FG_GPS_UART_ENABLED 1
#endif
namespace FGGps {
void begin();
void tick();
FGNmea::Fix snapshot();
bool hasFreshFix();
bool receiving();
}
