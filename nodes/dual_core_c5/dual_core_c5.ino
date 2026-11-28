// DUAL CORE link bring-up. BLE heartbeat only, no RF capture.
#include <Arduino.h>
#include <BLEDevice.h>
#include <BLEAdvertising.h>
static const char* SERVICE="7a3c1001-cc51-4c50-9a11-706169726564";
void setup(){
 Serial.begin(115200);
 BLEDevice::init("C5-01");
 BLEAdvertising* adv=BLEDevice::getAdvertising();
 adv->addServiceUUID(SERVICE);
 adv->start();
 Serial.println("[DUAL CORE] C5-01 heartbeat advertising");
}
void loop(){delay(1000);}
