#include "fg_rfintel.h"
#include "fg_array_records.h"
#include <cstring>

namespace {
using namespace FGRFIntel;
constexpr size_t Top=24;
struct Sample {
 Summary info{};
 FGAccessPoint top[Top]{};
 size_t count=0;
};
Sample staged{};
WifiUnion<WifiCapacity> identities{};
uint32_t last=0;
bool initialized=false;

void ingest(Sample& s,const FGAccessPoint& ap){
 identities.add(ap.bssid);
 // Keep one entry per BSSID in the strongest bounded list.
 size_t i=0;
 while(i<s.count&&memcmp(s.top[i].bssid,ap.bssid,6))++i;
 if(i<s.count){
   if(s.top[i].rssi>=ap.rssi)return;
   for(size_t j=i+1;j<s.count;++j)s.top[j-1]=s.top[j];
   --s.count;
 }
 size_t pos=0;
 while(pos<s.count&&s.top[pos].rssi>=ap.rssi)++pos;
 if(pos>=Top)return;
 if(s.count<Top)++s.count;
 for(size_t j=s.count-1;j>pos;--j)s.top[j]=s.top[j-1];
 s.top[pos]=ap;
}

Source describe(const FGArrayRecords::Snapshot& s){
 Source result{};result.available=s.valid;result.fresh=s.valid&&fresh(s.ageMs);
 result.ageMs=s.ageMs;result.records=s.valid?s.count:0;result.partial=s.valid&&s.truncated;
 return result;
}

// Read one coherent role. Roll back both the compact identity list and
// top list if a background GATT publication invalidates a read.
bool remote(Sample& s,uint8_t role,Source& source){
 const auto start=FGArrayRecords::status(role);source=describe(start);
 if(!source.fresh)return false;
 if(start.count>128){source.partial=true;source.fresh=false;return false;}
 const size_t previous=identities.count;
 const bool overflow=identities.overflow;
 FGAccessPoint saved[Top];memcpy(saved,s.top,sizeof(saved));
 const size_t count=s.count;
 bool ok=true;
 for(uint16_t i=0;i<start.count;++i){
   uint8_t raw[FGArrayRecords::RecordBytes]{};
   if(!FGArrayRecords::record(role,start,i,raw)){ok=false;break;}
   // Authenticated Wi-Fi wire layout: BSSID[6], SSID[33], RSSI, channel.
   FGAccessPoint ap{};memcpy(ap.bssid,raw,6);memcpy(ap.ssid,raw+6,33);
   ap.ssid[32]=0;ap.rssi=(int8_t)raw[39];ap.channel=raw[40];
   ap.ageSeconds=start.ageMs/1000;ap.active=true;
   ingest(s,ap);
 }
 const auto end=FGArrayRecords::status(role);
 if(!ok||!sameSurvey(start,end)||!fresh(end.ageMs)){
   identities.count=previous;identities.overflow=overflow;
   memcpy(s.top,saved,sizeof(saved));s.count=count;
   source=describe(end);source.fresh=false;source.partial=true;return false;
 }
 source=describe(end);return true;
}
}
namespace FGRFIntel {
void tick(){
 const uint32_t now=millis();
 if(initialized&&uint32_t(now-last)<1000)return;
 initialized=true;last=now;
 staged.info=Summary{};staged.count=0;identities.clear();
 const auto local=FGCore::snapshot();
 auto& info=staged.info;
 info.local.available=local.running&&!FGCore::offline();
 info.local.fresh=info.local.available&&!FGCore::hopPaused();
 if(info.local.fresh){
   // Iterate existing local cache without allocating a second full AP cache.
   FGCore::visitActiveAccessPoints([](const FGAccessPoint& ap,void*){ingest(staged,ap);++staged.info.local.records;},nullptr);
   info.local.partial=info.local.records>=128;
 }
 remote(staged,1,info.wifi2g);
 remote(staged,2,info.wifi5g);
 info.ble=describe(FGArrayRecords::status(3));
 info.wifi=identities.count;
 info.partial=!info.local.fresh||info.local.partial||!info.wifi2g.fresh||info.wifi2g.partial||!info.wifi5g.fresh||info.wifi5g.partial||identities.overflow;
 if(staged.count){
   const auto& ap=staged.top[0];info.strongestRSSI=ap.rssi;
   info.strongestChannel=ap.channel;memcpy(info.strongestSSID,ap.ssid,33);
 }
}
Summary status(){return staged.info;}
size_t copyAccessPoints(FGAccessPoint* out,size_t capacity){
 if(!out)return 0;
 const size_t n=capacity<staged.count?capacity:staged.count;
 memcpy(out,staged.top,n*sizeof(*out));return n;
}
}
