#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>

// Passive, session-local observations for explicitly enrolled test/owned devices.
// No GPS, storage, cross-address matching or automatic enrollment.
namespace FGGhostHistory {
struct Record {
 uint8_t address[6]={}, addressType=0; int8_t rssi=0;
 uint8_t flags=0; uint16_t manufacturer=0; char name[25]={}; uint8_t service[16]={};
};
struct Device {
 Record latest{};
 bool enrolled=false, seen=false, present=false, reappeared=false;
 uint8_t misses=0; uint32_t firstMs=0,lastMs=0,surveys=0,returns=0;
 int8_t peak=-127; int16_t meanQ8=0;
};
class History {
 public:
 static constexpr size_t Capacity=16;
 const Device& at(size_t i) const { return devices_[i]; } // caller checks i<Capacity
 bool enroll(const uint8_t* address,uint8_t type) {
  if(!address||type>3)return false;
  bool nonzero=false;for(unsigned j=0;j<6;++j)nonzero|=address[j]!=0;
  if(!nonzero)return false;
  if(find(address,type)>=0)return true;
  for(auto& d:devices_)if(!d.enrolled){d=Device{};d.enrolled=true;d.latest.addressType=type;memcpy(d.latest.address,address,6);return true;}
  return false;
 }
 // Input: an authenticated, fully assembled survey, never an individual page.
 // owner + survey is the snapshot identity; only one current scanner owner.
 // Caller must reject stale/out-of-order snapshots and reset on session changes.
 bool ingest(uint64_t owner,uint64_t survey,const Record* records,size_t n,bool truncated,uint32_t now) {
  if(!owner||!survey||n>128||(n&&!records))return false;
  if(owner_==owner&&survey_==survey)return false;
  for(size_t j=0;j<n;++j)if(records[j].addressType>3||records[j].rssi>0||records[j].rssi<-127||(records[j].flags&~3u)||records[j].name[24])return false;
  const bool changed=owner_!=owner;
  if(changed){for(auto& d:devices_)if(d.enrolled){Record id{};memcpy(id.address,d.latest.address,6);id.addressType=d.latest.addressType;d=Device{};d.enrolled=true;d.latest=id;}}
  owner_=owner;survey_=survey;
  for(auto& d:devices_){
   if(!d.enrolled)continue;
   const Record* best=nullptr;
   for(size_t j=0;j<n;++j)if(same(d.latest,records[j])&&(!best||records[j].rssi>best->rssi))best=&records[j];
   d.reappeared=false;
   if(!best){
    // Truncation invalidates negative evidence; never infer absence from it.
    if(!truncated&&d.seen){if(d.misses<2)++d.misses;if(d.misses>=2)d.present=false;}
    continue;
   }
   if(!d.seen){d.firstMs=now;d.meanQ8=(int16_t)best->rssi*256;d.seen=true;}
   else {if(!d.present&&d.misses>=2){d.reappeared=true;if(d.returns<UINT32_MAX)++d.returns;}d.meanQ8=(int16_t)((3*(int32_t)d.meanQ8+(int32_t)best->rssi*256)/4);}
   d.latest=*best;d.lastMs=now;d.present=true;d.misses=0;
   if(d.surveys<UINT32_MAX)++d.surveys;
   if(best->rssi>d.peak)d.peak=best->rssi;
  }
  return true;
 }
 // Do not carry recurrence across bridge/worker reboot or transport session reset.
 void resetSession(){owner_=survey_=0;for(auto& d:devices_)if(d.enrolled){Record id{};memcpy(id.address,d.latest.address,6);id.addressType=d.latest.addressType;d=Device{};d.enrolled=true;d.latest=id;}}
 private:
 Device devices_[Capacity]{};uint64_t owner_=0,survey_=0;
 static bool same(const Record& a,const Record& b){return a.addressType==b.addressType&&!memcmp(a.address,b.address,6);}
 int find(const uint8_t* a,uint8_t t)const{for(size_t i=0;i<Capacity;++i)if(devices_[i].enrolled&&devices_[i].latest.addressType==t&&!memcmp(devices_[i].latest.address,a,6))return (int)i;return -1;}
};
}
