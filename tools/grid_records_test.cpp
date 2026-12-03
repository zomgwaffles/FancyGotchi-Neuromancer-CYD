// P5.2F host fixture: shared survey record layouts (include/grid_records.h).
// Everything the bridge/node accept must also be accepted by the CYD
// (GridIngest::recordValid), and the v1 rules are kept.
// g++ -std=c++11 -Wall -Wextra -Werror tools/grid_records_test.cpp -o grid_records_test
#include "../include/grid_records.h"
#include "../include/grid_ingest.h"
#include <cassert>
#include <cstdio>
#include <cstring>
using GridRecords::valid;

static void hand(){
 using namespace GridRecords;
 uint8_t d[BYTES];
 auto wifi=[&](uint8_t ch,int8_t rssi){memset(d,0,BYTES);Wifi w;const uint8_t b[6]={0x02,1,2,3,4,5};memcpy(w.bssid,b,6);strcpy(w.ssid,"NET");w.rssi=rssi;w.channel=ch;memcpy(d,&w,sizeof(w));};
 wifi(6,-60);assert(valid(Wifi2G,d)&&!valid(Wifi5G,d)&&!valid(Ble,d)&&!valid(0,d)&&!valid(4,d));
 wifi(14,0);assert(valid(Wifi2G,d));wifi(15,-1);assert(valid(Wifi5G,d)&&!valid(Wifi2G,d));
 wifi(177,-1);assert(valid(Wifi5G,d));wifi(178,-1);assert(!valid(Wifi5G,d));wifi(0,-1);assert(!valid(Wifi2G,d));
 wifi(6,1);assert(!valid(Wifi2G,d));
 wifi(6,-60);d[0]|=1;assert(!valid(Wifi2G,d));                        // multicast
 wifi(6,-60);memset(d,0,6);assert(!valid(Wifi2G,d));
 wifi(6,-60);d[38]='x';assert(!valid(Wifi2G,d));                      // ssid[32]
 auto ble=[&](uint8_t type,int8_t rssi,uint8_t flags){memset(d,0,BYTES);BleRec r;const uint8_t a[6]={9,8,7,6,5,4};memcpy(r.address,a,6);r.addressType=type;r.rssi=rssi;r.flags=flags;strcpy(r.name,"TAG");memcpy(d,&r,sizeof(r));};
 ble(3,-70,3);assert(valid(Ble,d)&&!valid(Wifi2G,d));
 ble(4,-70,0);assert(!valid(Ble,d));ble(0,1,0);assert(!valid(Ble,d));ble(0,-128,0);assert(!valid(Ble,d));ble(0,-127,0);assert(valid(Ble,d));
 ble(0,-70,4);assert(!valid(Ble,d));ble(0,-70,0);d[35]='x';assert(!valid(Ble,d));memset(d,0,6);assert(!valid(Ble,d));
 assert(offsetof(BleRec,name)==11&&offsetof(BleRec,service)==36&&offsetof(Wifi,rssi)==39&&offsetof(Wifi,channel)==40);
 const uint8_t k1[7]={1,2,3,4,5,6,0},k2[7]={1,2,3,4,5,6,1};
 assert(sameKey(Wifi2G,k1,k2)&&!sameKey(Ble,k1,k2)&&keyBytes(Ble)==7&&keyBytes(Wifi5G)==6);
}

int main(){
 hand();
 // Random records biased towards valid ones: bridge-valid implies CYD-valid.
 uint32_t x=12345;auto rnd=[&](){x^=x<<13;x^=x>>17;x^=x<<5;return x;};
 unsigned accepted[4]={};
 for(unsigned n=0;n<400000;++n){
  uint8_t d[GridRecords::BYTES];for(auto& b:d)b=uint8_t(rnd());
  if(rnd()&1){d[0]&=0xFE;d[38]=0;d[35]=0;d[39]|=0x80;d[7]|=0x80;d[6]&=3;d[8]&=3;d[40]=uint8_t(1+rnd()%177);}
  for(uint8_t role=0;role<=4;++role){
   const bool br=valid(role,d);
   if(br){++accepted[role<4?role:0];assert(GridIngest::recordValid(role,d));}
  }
 }
 assert(accepted[1]&&accepted[2]&&accepted[3]&&!accepted[0]);
 printf("accepted 2G=%u 5G=%u BLE=%u\ngrid_records_test PASS\n",accepted[1],accepted[2],accepted[3]);
 return 0;
}
