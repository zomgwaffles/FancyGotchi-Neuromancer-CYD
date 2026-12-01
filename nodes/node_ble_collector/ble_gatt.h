#pragma once
#include "array_gatt.h"

constexpr uint8_t BLE_SURVEY_KIND=12;
constexpr char BLE_SURVEY_SERVICE[]="7a3c2811-cc51-4c50-9a11-706169726564";
constexpr char BLE_SURVEY_REQUEST[]="7a3c2812-cc51-4c50-9a11-706169726564";
constexpr char BLE_SURVEY_REPLY[]="7a3c2813-cc51-4c50-9a11-706169726564";
constexpr unsigned BLE_MAX_RECORDS=128, BLE_PAGE_RECORDS=8;
struct __attribute__((packed)) BleRecord {
 uint8_t address[6]={}; // NimBLE native byte order
 uint8_t addressType=0;
 int8_t rssi=0;
 uint8_t flags=0; // bit 0: manufacturer ID, bit 1: first advertised service UUID
 uint16_t manufacturer=0;
 char name[25]={}; // first 24 bytes, NUL terminated
 uint8_t service[16]={}; // normalized 128-bit UUID, display byte order
};
struct __attribute__((packed)) BlePage {
 uint8_t magic=0xb2,version=1;
 uint32_t epoch=0,seq=0;
 uint64_t node=0,nonce=0;
 uint32_t ageMs=0,durationMs=0;
 uint16_t total=0,offset=0,filtered=0;
 uint8_t count=0,truncated=0;
 BleRecord records[BLE_PAGE_RECORDS]={};
 uint8_t tag[16]={};
};
static_assert(sizeof(BleRecord)==52,"BLE record layout");
static_assert(sizeof(BlePage)==474,"BLE page layout");
static_assert(sizeof(BlePage)<=512,"GATT attribute limit");
inline bool bleRecordValid(const BleRecord& r){
 bool nonzero=false;for(auto b:r.address)nonzero|=b!=0;
 return nonzero && r.addressType<=3 && r.rssi<=0 && r.rssi>=-127 &&
  !(r.flags&~3u) && r.name[24]==0;
}
inline bool bleSameAddress(const BleRecord& a,const BleRecord& b){
 return a.addressType==b.addressType && !memcmp(a.address,b.address,6);
}