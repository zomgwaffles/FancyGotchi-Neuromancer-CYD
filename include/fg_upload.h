#pragma once
#include <Arduino.h>
namespace FGUpload {
void begin();
bool configure(const String& ssid,const String& password,const String& apiKey);
String ssid();
bool configured();
bool connected();
String lastResult();
bool upload(const char* filename);
bool takeAccepted(); // one-shot confirmation of server acceptance
}
