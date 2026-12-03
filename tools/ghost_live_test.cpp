// P5.2F F5: GHOST LIVE union over several fresh BLE sources.
// g++ -std=c++11 -Wall -Wextra -Werror -Iinclude tools/ghost_live_test.cpp
#include "fg_ghost_live.h"
#include <cassert>
#include <cstdio>
using FGGhostLive::Union;using FGGhostLive::Snapshot;
struct Rec {uint8_t d[52];};
static Rec dev(uint8_t id,uint8_t type,int8_t rssi){Rec r{};r.d[0]=id;r.d[1]=0xA0;r.d[6]=type;r.d[7]=(uint8_t)rssi;return r;}
struct Src {Snapshot s;Rec r[200];};
static Src srcs[3];
static Src& make(unsigned i,uint64_t worker,uint64_t survey){
 Src& x=srcs[i];x=Src{};x.s.valid=true;x.s.bridge=1;x.s.session=2;x.s.worker=worker;x.s.generation=1;x.s.survey=survey;
 x.s.role=GridScheduler::Ble;x.s.ageMs=1000+i*1000;return x;
}
static bool broken=false;
static bool reader(const Snapshot& s,uint16_t i,uint8_t (&out)[52]){
 if(broken)return false;
 for(auto& x:srcs)if(GridCydRecords::same(x.s,s)&&i<s.count){memcpy(out,x.r[i].d,52);return true;}
 return false;
}
int main(){
 static Union u;
 Src& a=make(0,10,1);Src& b=make(1,20,1);
 a.r[a.s.count++]=dev(1,0,-70);a.r[a.s.count++]=dev(2,0,-60);
 b.r[b.s.count++]=dev(1,0,-50);b.r[b.s.count++]=dev(1,1,-90); // same address, other type: distinct
 Snapshot use[2]={a.s,b.s};
 assert(u.build(use,2,reader)&&u.count==3&&u.sources==2&&!u.partial()&&u.ageMs==1000);
 uint8_t raw[52];
 assert(u.row(0,reader,raw)&&raw[0]==1&&raw[6]==0&&(int8_t)raw[7]==-50&&u.rows[0].source==1); // strongest copy
 assert(u.row(2,reader,raw)&&raw[6]==1);
 assert(u.same(use,2)&&u.sameSession(use,2));
 // B moves to a new survey: union is stale, row reads fail identity.
 Snapshot moved[2]={a.s,b.s};moved[1].survey=2;assert(!u.same(moved,2)&&u.sameSession(moved,2));
 srcs[1].s.survey=2;assert(!u.row(0,reader,raw));srcs[1].s.survey=1;
 // Truncated source marks the union partial.
 use[1].truncated=true;srcs[1].s.truncated=true;assert(u.build(use,2,reader)&&u.partial());
 // Read failure: invalid, nothing kept.
 broken=true;assert(!u.build(use,2,reader)&&!u.valid&&!u.count);broken=false;
 // A source is capped at 128 records; two disjoint 100-record sources overflow
 // the 128-row union: capped and partial.
 Src& c=make(2,30,1);for(unsigned i=0;i<150;++i)c.r[c.s.count++]=dev(uint8_t(i),2,-40);
 Snapshot one[1]={c.s};assert(u.build(one,1,reader)&&u.count==128&&!u.overflow);
 Src& d=make(0,40,1);for(unsigned i=0;i<100;++i){d.r[d.s.count]=dev(uint8_t(i),2,-40);d.r[d.s.count++].d[1]=0xB0;}
 c.s.count=100;Snapshot big[2]={d.s,c.s};assert(u.build(big,2,reader)&&u.count==128&&u.overflow&&u.partial());
 // Other session: not sameSession.
 Snapshot o[1]={c.s};o[0].session=9;assert(!u.sameSession(o,1));
 printf("GHOST LIVE: PASS, %zu bytes\n",sizeof(Union));
}
