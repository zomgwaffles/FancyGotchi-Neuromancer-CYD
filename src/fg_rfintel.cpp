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
 uint8_t aps5[200]{};   // unique APs per 5 GHz channel number (busiest -> info)
};
Sample staged{};
WifiUnion<WifiCapacity> identities{};
uint32_t last=0;
bool initialized=false;

void ingest(Sample& s,const FGAccessPoint& ap){
 const bool fresh=identities.add(ap.bssid);
 const uint8_t ch=ap.channel;
 if(ch>=1&&ch<=14){
   auto& best=s.info.channelBest[ch-1];if(!best||ap.rssi>best)best=ap.rssi;
   if(fresh&&s.info.channelAps[ch-1]<255)++s.info.channelAps[ch-1];
 }else if(fresh&&ch<200&&ch>14){
   ++s.info.aps5;if(s.aps5[ch]<255)++s.aps5[ch];
 }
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

// Coverage of one array role from the current profile window. Disabled is
// OFF, not a fault; fresh/records are filled only by entries actually read.
Source describe(const GridIngest::RoleStatus& c){
 Source r{};r.off=c.coverage==GridIngest::Disabled;r.available=c.snapshots>0;
 r.ageMs=c.newestAgeMs;r.partial=c.coverage==GridIngest::Partial;return r;
}

// Read one coherent snapshot (one worker). Roll back both the compact
// identity list and top list if the snapshot is replaced during the read.
bool entry(Sample& s,const GridCydRecords::Snapshot& e){
 if(e.count>128)return false;
 const size_t previous=identities.count;
 const bool overflow=identities.overflow;
 FGAccessPoint saved[Top];memcpy(saved,s.top,sizeof(saved));
 const size_t count=s.count;
 // Channel tallies roll back with the identities.
 uint8_t aps[14],aps5[200];int8_t best[14];const uint16_t total5=s.info.aps5;
 memcpy(aps,s.info.channelAps,14);memcpy(best,s.info.channelBest,14);memcpy(aps5,s.aps5,sizeof(aps5));
 for(uint16_t i=0;i<e.count;++i){
   uint8_t raw[FGArrayRecords::RecordBytes]{};
   if(!FGArrayRecords::entryRecord(e,i,raw)){
     identities.count=previous;identities.overflow=overflow;
     memcpy(s.top,saved,sizeof(saved));s.count=count;
     memcpy(s.info.channelAps,aps,14);memcpy(s.info.channelBest,best,14);memcpy(s.aps5,aps5,sizeof(aps5));s.info.aps5=total5;
     return false;
   }
   // Authenticated Wi-Fi wire layout: BSSID[6], SSID[33], RSSI, channel.
   FGAccessPoint ap{};memcpy(ap.bssid,raw,6);memcpy(ap.ssid,raw+6,33);
   ap.ssid[32]=0;ap.rssi=(int8_t)raw[39];ap.channel=raw[40];
   ap.ageSeconds=e.ageMs/1000;ap.active=true;
   ingest(s,ap);
 }
 return true;
}

// Every fresh Wi-Fi snapshot (2.4 and 5 GHz, one per worker) into the same
// union / top list; several workers may share a band.
void remote(Sample& s,Summary& info){
 info.wifi2g=describe(FGArrayRecords::coverage(1));
 info.wifi5g=describe(FGArrayRecords::coverage(2));
 GridCydRecords::Snapshot list[GridIngest::CydCache::Buffers];
 const unsigned n=FGArrayRecords::entries(3,list,GridIngest::CydCache::Buffers);
 for(unsigned i=0;i<n;++i){
   const auto& e=list[i];if(!e.fresh)continue;
   Source& src=e.role==1?info.wifi2g:info.wifi5g;if(src.off)continue;
   if(!entry(s,e)){src.partial=true;continue;}
   src.fresh=true;++src.sources;src.records=uint16_t(src.records+e.count);src.partial|=e.truncated;
 }
}
}
namespace FGRFIntel {
void tick(){
 const uint32_t now=millis();
 if(initialized&&uint32_t(now-last)<1000)return;
 initialized=true;last=now;
 staged.info=Summary{};staged.count=0;identities.clear();memset(staged.aps5,0,sizeof(staged.aps5));
 const auto local=FGCore::snapshot();
 auto& info=staged.info;
 info.local.available=local.running&&!FGCore::offline();
 info.local.fresh=info.local.available&&!FGCore::hopPaused();
 if(info.local.fresh){
   // Iterate existing local cache without allocating a second full AP cache.
   FGCore::visitActiveAccessPoints([](const FGAccessPoint& ap,void*){ingest(staged,ap);++staged.info.local.records;},nullptr);
   info.local.partial=info.local.records>=128;
 }
 remote(staged,info);
 // BLE is coverage metadata here (GHOST reads the records).
 const auto ble=FGArrayRecords::coverage(3);info.ble=describe(ble);
 info.ble.fresh=ble.fresh>0;info.ble.sources=ble.fresh;info.ble.records=ble.records;
 info.window=FGArrayRecords::window();
 info.wifi=identities.count;
 for(unsigned ch=15;ch<200;++ch)if(staged.aps5[ch]>info.busy5Aps){info.busy5Aps=staged.aps5[ch];info.busy5=(uint8_t)ch;}
 // A role the profile does not ask for is not a gap.
 const auto gap=[](const Source& v){return !v.off&&(!v.fresh||v.partial);};
 info.partial=!info.local.fresh||info.local.partial||gap(info.wifi2g)||gap(info.wifi5g)||identities.overflow;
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
