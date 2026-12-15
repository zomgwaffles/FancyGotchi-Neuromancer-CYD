#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

// Pure, bounded read-model primitives. No allocation, storage or radio control.
namespace FGRFIntel {
constexpr uint32_t FreshMs=30000;
constexpr size_t WifiCapacity=384; // local + array Wi-Fi union; overflow marks the sample partial
struct Identity {uint8_t bytes[6];};
template<size_t N> struct WifiUnion {
 Identity keys[N];
 size_t count=0;
 bool overflow=false;
 void clear(){count=0;overflow=false;}
 bool add(const uint8_t* mac){
  for(size_t i=0;i<count;++i)if(!memcmp(keys[i].bytes,mac,6))return false;
  if(count==N){overflow=true;return false;}
  memcpy(keys[count++].bytes,mac,6);return true;
 }
};
inline bool fresh(uint32_t age){return age<=FreshMs;}
template<class S> inline bool sameSurvey(const S& a,const S& b){
 return a.valid&&b.valid&&a.bridge==b.bridge&&a.session==b.session&&a.owner==b.owner&&a.survey==b.survey&&a.count==b.count&&a.truncated==b.truncated;
}
struct Source {
 uint32_t ageMs=0;
 uint16_t records=0;
 uint8_t sources=0; // array: fresh snapshots included (one per worker)
 bool available=false,fresh=false,partial=false;
 bool off=false;    // array: the current profile does not ask for this role
};
struct Summary {
 Source local,wifi2g,wifi5g,ble;
 uint16_t wifi=0;
 int16_t strongestRSSI=-100;
 uint8_t strongestChannel=0;
 char strongestSSID[33]={};
 bool partial=false;
 uint8_t window=0; // GridProfile::State of the array window (0 offline)
 // Per-channel view of the same union: unique APs and best RSSI (0 = none)
 // on 2.4 GHz channels 1-14, unique 5 GHz APs and the busiest 5 GHz channel.
 uint8_t channelAps[14]={};
 int8_t channelBest[14]={};
 uint16_t aps5=0;
 uint8_t busy5=0,busy5Aps=0;
};
}
