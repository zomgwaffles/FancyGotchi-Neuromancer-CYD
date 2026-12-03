#pragma once
#include <stdint.h>
#include <string.h>
// P5.2F survey record layouts (52-byte slots), shared by the v2 node (builds
// them), bridge (validates every uploaded record) and CYD. Pure: no Arduino.
// Same bytes and rules as v1 (array_gatt.h DualAP/dualAPValid, survey_upload.h
// GridBleRecord/gridBleValid); everything accepted here is also accepted by
// GridIngest::recordValid on the CYD (tools/grid_records_test.cpp).
namespace GridRecords {
constexpr unsigned BYTES=52;
enum : uint8_t {Wifi2G=1,Wifi5G=2,Ble=3};
struct __attribute__((packed)) Wifi {          // = v1 DualAP, zero padded to 52
 uint8_t bssid[6]={};char ssid[33]={};int8_t rssi=0;uint8_t channel=0;
};
struct __attribute__((packed)) BleRec {        // = v1 GridBleRecord
 uint8_t address[6]={},addressType=0;int8_t rssi=0;
 uint8_t flags=0;uint16_t manufacturer=0;char name[25]={};uint8_t service[16]={};
};
static_assert(sizeof(Wifi)==41&&sizeof(Wifi)<=BYTES,"Wi-Fi layout");
static_assert(sizeof(BleRec)==BYTES,"BLE layout");
enum BleFlag : uint8_t {HasManufacturer=1,HasService=2};

inline bool nonzero(const uint8_t* b,unsigned n){uint8_t x=0;for(unsigned i=0;i<n;++i)x|=b[i];return x!=0;}
inline bool wifiValid(const Wifi& r){
 return nonzero(r.bssid,6)&&!(r.bssid[0]&1)&&r.channel>=1&&r.channel<=177&&r.rssi<=0&&r.ssid[32]==0;
}
inline bool bleValid(const BleRec& r){
 return nonzero(r.address,6)&&r.addressType<=3&&r.rssi<=0&&r.rssi>=-127&&!(r.flags&~3u)&&r.name[24]==0;
}
// One 52-byte slot for the given role (band split for Wi-Fi).
inline bool valid(uint8_t role,const uint8_t* d){
 if(role==Ble){BleRec r;memcpy(&r,d,sizeof(r));return bleValid(r);}
 if(role!=Wifi2G&&role!=Wifi5G)return false;
 Wifi r;memcpy(&r,d,sizeof(r));
 return wifiValid(r)&&(role==Wifi2G?r.channel<=14:r.channel>14);
}
// Exact identity: Wi-Fi BSSID (6 bytes), BLE address + type (7 bytes).
inline unsigned keyBytes(uint8_t role){return role==Ble?7u:6u;}
inline bool sameKey(uint8_t role,const uint8_t* a,const uint8_t* b){return !memcmp(a,b,keyBytes(role));}
}
