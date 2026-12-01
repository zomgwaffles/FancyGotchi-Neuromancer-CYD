#pragma once
#include <stdint.h>
namespace GridJobs {
constexpr uint32_t NODE_LEASE_MS=15000, BRIDGE_HOLD_MS=25000;
enum Role : uint8_t { STANDBY=0, WIFI_2G=1, WIFI_5G=2, BLE_SCAN=3 };
inline bool due(uint32_t now,uint32_t deadline){return (int32_t)(now-deadline)>=0;}
inline const char* name(uint8_t role){switch(role){case WIFI_2G:return "WIFI_2G";case WIFI_5G:return "WIFI_5G";case BLE_SCAN:return "BLE_SCAN";default:return "STANDBY";}}
struct Slot {uint64_t owner=0;uint32_t until=0;};
struct Registry {
 Slot slots[3];
 void expire(uint32_t now){for(auto& s:slots)if(s.owner&&due(now,s.until))s=Slot{};}
 uint8_t request(uint64_t id,uint32_t now){
  if(!id)return STANDBY;
  expire(now);
  for(unsigned i=0;i<3;++i)if(slots[i].owner==id){slots[i].until=now+BRIDGE_HOLD_MS;return i+1;}
  for(unsigned i=0;i<3;++i)if(!slots[i].owner){slots[i].owner=id;slots[i].until=now+BRIDGE_HOLD_MS;return i+1;}
  return STANDBY;
 }
};
}
