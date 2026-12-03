// GHOST session history: single-source behaviour (unchanged rules) and the
// P5.2F F5 merged round over several BLE sources (design note D4).
// g++ -std=c++11 -Wall -Wextra -Werror -Iinclude tools/ghost_session_test.cpp
#include "fg_ghost_session.h"
#include <cassert>
#include <cstdio>
#include <initializer_list>
using namespace FGGhostSession;
struct Rec {uint8_t d[52];};
static Rec dev(uint8_t id,int8_t rssi){Rec r{};r.d[0]=id;r.d[6]=0;r.d[7]=(uint8_t)rssi;return r;}
// One source: worker w with up to 4 records.
struct Src {Snapshot s;Rec r[4];};
static Src src(uint64_t worker,uint64_t survey){
 Src x{};x.s.valid=true;x.s.bridge=1;x.s.session=2;x.s.worker=worker;x.s.generation=1;x.s.survey=survey;
 x.s.role=GridScheduler::Ble;x.s.ageMs=1000;return x;
}
static void put(Src& x,const Rec& r){x.r[x.s.count++]=r;}
static Src* table[3];static unsigned tables=0;
static bool fail=false;
static bool reader(const Snapshot& s,uint16_t i,uint8_t (&out)[52]){
 if(fail&&i==0)return false;
 for(unsigned t=0;t<tables;++t)if(GridCydRecords::same(table[t]->s,s)&&i<s.count){memcpy(out,table[t]->r[i].d,52);return true;}
 return false;
}
static bool verifier(const Snapshot&){return true;}
static uint8_t feed(Session& h,uint32_t now,std::initializer_list<Src*> list){
 Snapshot l[3];tables=0;for(auto* p:list){table[tables]=p;l[tables++]=p->s;}
 return h.ingest(l,tables,now,reader,verifier);
}
static void singleSource(){
 Session h;Key k[2]{};k[0].bytes[0]=1;k[1].bytes[0]=2;k[1].bytes[6]=1; // rotating: excluded
 Src a=src(3,4);put(a,dev(1,-65));put(a,dev(9,-40));
 assert(h.configure(k,2,&a.s,1)&&h.count()==1&&!h.pending(&a.s,1));
 ++a.s.survey;assert(feed(h,100,{&a})==First&&h.eventCount()==1&&h.device(0).surveys==1);
 assert(!feed(h,101,{&a})&&h.device(0).surveys==1);
 assert(!h.configure(k,2,&a.s,1)&&h.eventCount()==1);
 Src e=src(3,10);e.s.truncated=true;feed(h,200,{&e});assert(h.device(0).misses==0&&!strcmp(h.presence(0),"PARTIAL"));
 e.s.truncated=false;++e.s.survey;feed(h,300,{&e});assert(h.device(0).present&&!strcmp(h.presence(0),"MISSED 1"));
 ++e.s.survey;assert(feed(h,400,{&e})==Missed&&!h.device(0).present);
 ++a.s.survey;assert(feed(h,500,{&a})==Returned&&h.device(0).returns==1&&h.eventCount()==3);
 // Gap: history cleared at the next round.
 h.unavailable();assert(!strcmp(h.presence(0),"UNKNOWN"));++a.s.survey;assert(feed(h,600,{&a})==First&&h.device(0).returns==0);
 // Read failure mid-round: nothing committed, no gap; retried later.
 ++a.s.survey;fail=true;assert(!feed(h,700,{&a})&&h.fresh()&&h.device(0).surveys==1);fail=false;
 assert(feed(h,701,{&a})==0&&h.device(0).surveys==2&&h.eventCount()==1);
 // Verify failure: nothing committed.
 ++a.s.survey;Snapshot l[1]={a.s};table[0]=&a;tables=1;
 assert(!h.ingest(l,1,800,reader,[](const Snapshot&){return false;})&&h.device(0).surveys==2);
 // Bridge session change clears history.
 ++a.s.survey;++a.s.session;assert(feed(h,900,{&a})==First&&h.eventCount()==1);
 // Stale or wrong-role sources are not usable.
 Src st=src(3,99);st.s.ageMs=30001;assert(!h.pending(&st.s,1));
 Src wf=src(3,98);wf.s.role=GridScheduler::Wifi2G;assert(!h.pending(&wf.s,1));
 assert(h.configure(nullptr,0,nullptr,0)&&h.count()==0&&h.eventCount()==0);
}
static void merged(){
 Session h;Key k[2]{};k[0].bytes[0]=1;k[1].bytes[0]=2;
 Src a=src(10,1),b=src(20,1),c=src(30,1);
 assert(h.configure(k,2,nullptr,0));
 // A sees device 1 (-70), B sees device 1 (-50) and 2: strongest kept.
 put(a,dev(1,-70));put(b,dev(1,-50));put(b,dev(2,-60));
 assert(feed(h,100,{&a,&b})==First&&h.sources()==2);
 assert(h.device(0).latest.rssi==-50&&h.device(1).seen&&h.device(0).surveys==1);
 assert(!h.pending(&a.s,1)); // A alone: already in the last round
 // B rescans without device 1; A's fresh survey still has it: no miss.
 Src b2=src(20,2);put(b2,dev(2,-61));
 assert(feed(h,200,{&a,&b2})==0&&!strcmp(h.presence(0),"SEEN")&&h.device(0).misses==0);
 assert(h.device(0).latest.rssi==-70); // strongest of this round
 // A rescans without device 1 too: first miss, then a second round: absent.
 Src a2=src(10,2);put(a2,dev(2,-62));
 feed(h,300,{&a2,&b2});assert(!strcmp(h.presence(0),"MISSED 1"));
 Src b3=src(20,3);put(b3,dev(2,-63));
 assert(feed(h,400,{&a2,&b3})==Missed&&!strcmp(h.presence(0),"NOT SEEN"));
 // A third source sees it again: reappears.
 put(c,dev(1,-80));assert(feed(h,500,{&a2,&b3,&c})==Returned&&h.device(0).returns==1);
 // Any truncated source: no negative evidence for that round.
 Src a3=src(10,3);a3.s.truncated=true;Src b4=src(20,4);
 feed(h,600,{&a3,&b4});assert(h.partial()&&h.device(0).misses==0&&h.device(1).misses==0);
 // Worker reassignment inside the same session keeps history.
 Src d=src(40,1);put(d,dev(1,-55));put(d,dev(2,-55));
 const uint32_t returns=h.device(0).returns;
 assert(feed(h,700,{&d})==0&&h.device(0).returns==returns&&h.device(0).surveys>=3);
 // Sources from another bridge session than the first are ignored.
 Src other=src(50,1);other.s.session=77;put(other,dev(1,-40));
 Snapshot use[Sources];Snapshot l[2]={d.s,other.s};assert(select(l,2,use)==1&&use[0].worker==40);
}
int main(){
 singleSource();merged();
 printf("GHOST SESSION: PASS (single + merged round), %zu bytes\n",sizeof(Session));
}
