// P5.2F F1 host fixture: per-entry CYD record facade and consumer cursors
// over GridIngest::Cache (include/grid_cyd_records.h).
// g++ -std=c++11 -Wall -Wextra -Werror tools/grid_cyd_records_test.cpp -o grid_cyd_records_test
#include "../include/grid_cyd_records.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <initializer_list>
using namespace GridProfile;
using GridScheduler::RFIntel;using GridScheduler::GhostSignal;
using GridScheduler::Wifi2G;using GridScheduler::Wifi5G;using GridScheduler::Ble;
using GridV2::HostReply;using GridV2::HostRequest;using GridV2::WorkerSlot;using GridV2::RecordReply;
using GridIngest::KeyUnion;using GridIngest::WIFI_ROLES;using GridIngest::BLE_ROLES;
using GridCydRecords::Snapshot;using GridCydRecords::Cursors;
static const uint64_t BRIDGE=0xB0,SESSION=0x5E55,CYD=0xC0;

struct Rec {uint8_t d[GridV2::RECORD_BYTES];};
static Rec wifi(uint8_t id,int8_t rssi,uint8_t ch){
 Rec r{};const uint8_t mac[6]={0x02,0x11,0x22,0x33,0x44,id};memcpy(r.d,mac,6);
 r.d[6]='N';r.d[39]=uint8_t(rssi);r.d[40]=ch;return r;
}
static Rec ble(uint8_t id,uint8_t type,int8_t rssi){
 Rec r{};const uint8_t mac[6]={id,0x55,0x44,0x33,0x22,0xC1};memcpy(r.d,mac,6);
 r.d[6]=type;r.d[7]=uint8_t(rssi);return r;
}
struct Set {Rec r[16];uint16_t n=0;Set& add(const Rec& x){r[n++]=x;return *this;}};
static Selection sel(GridScheduler::Profile p){Selection s;s.profile=p;return s;}
static HostRequest req(GridScheduler::Profile p){
 HostRequest q;q.bridge=BRIDGE;q.controller=CYD;q.session=SESSION;q.challenge=5;q.nonce=6;q.profile=p;q.flags=GridV2::HostGridBle;return q;
}
static HostReply reply(const HostRequest& q,GridScheduler::Profile p,uint32_t epoch,uint64_t session=SESSION){
 HostReply r;r.bridge=q.bridge;r.controller=q.controller;r.session=session;r.challenge=q.challenge;r.nonce=q.nonce;
 r.desiredProfile=p;r.effectiveProfile=p;r.epoch=epoch;r.flags=GridV2::HostGridBle|GridV2::HostSettled;return r;
}
// Workers must be added in ascending id order (hostReplyValid).
static void slot(HostReply& r,uint64_t worker,GridScheduler::Role role,uint32_t epoch,uint64_t survey,uint16_t records,uint32_t generation=0){
 WorkerSlot& w=r.workers[r.workerCount++];w.worker=worker;w.generation=generation?generation:uint32_t(worker);w.role=role;w.capabilities=GridScheduler::All;
 w.flags=GridV2::SlotAcked|GridV2::SlotComplete;w.survey=survey;w.surveyEpoch=epoch;w.records=records;
}
// Caller side of the cache's memory contract (as fg_dualcore.cpp does it):
// reap and free parked buffers, allocate bytesFor() outside the "lock",
// hand it to begin(); keep it on refusal and free it. Counts for leak checks.
static long liveAllocs=0;
template<unsigned N> static unsigned reapAll(GridIngest::Cache<N>& c){
 uint8_t* dead[GridIngest::Cache<N>::Graves];const unsigned n=c.reap(dead,GridIngest::Cache<N>::Graves);
 for(unsigned k=0;k<n;++k){free(dead[k]);--liveAllocs;}
 return n;
}
template<unsigned N> static bool start(GridIngest::Cache<N>& c,const HostReply& r,unsigned i,const Window& w,uint32_t sentAt){
 reapAll(c);
 const size_t b=GridIngest::Cache<N>::bytesFor(r,i);uint8_t* m=b?(uint8_t*)malloc(b):nullptr;
 if(m)++liveAllocs;
 if(c.begin(r,i,w,sentAt,m))return true;
 if(m){free(m);--liveAllocs;}
 return false;
}
template<unsigned N> static bool pull(GridIngest::Cache<N>& c,const HostReply& r,unsigned i,const Window& w,uint32_t sentAt,const Set& set){
 if(!start(c,r,i,w,sentAt))return false;
 const WorkerSlot& s=r.workers[i];
 for(uint16_t off=0;off<s.records;){
  RecordReply p;p.role=s.role;p.bridge=r.bridge;p.controller=r.controller;p.session=r.session;p.hostNonce=r.nonce;p.worker=s.worker;p.survey=s.survey;
  p.nonce=77;p.generation=s.generation;p.offset=off;p.total=s.records;
  const unsigned rem=s.records-off;p.count=uint8_t(rem<3?rem:3);
  for(unsigned k=0;k<p.count;++k)memcpy(p.data[k],set.r[off+k].d,GridV2::RECORD_BYTES);
  if(c.page(p)!=GridIngest::Ok)return false;
  off=uint16_t(off+p.count);
 }
 return c.finish()==GridIngest::Committed;
}
// A consumer (APDB / run intel shape): drain pending records of every listed
// entry into an exact union, one identity-checked record at a time.
template<unsigned S,unsigned N,size_t U,unsigned L> static unsigned drain(const GridIngest::Cache<S>& c,uint32_t now,uint8_t mask,Cursors<N>& cur,KeyUnion<U,L>& u){
 Snapshot list[GridV2::MAX_WORKERS];const unsigned n=GridCydRecords::entries(c,now,mask,list,GridV2::MAX_WORKERS);
 unsigned read=0;
 for(unsigned i=0;i<n;++i){
  auto* x=cur.at(list[i],list,n);
  while(Cursors<N>::pending(x,list[i])){
   uint8_t raw[GridV2::RECORD_BYTES];if(!GridCydRecords::record(c,list[i],x->offset,raw))break;
   u.add(raw);++x->offset;++read;
  }
 }
 return read;
}

static void wifiEntries(uint32_t t){
 const HostRequest q=req(RFIntel);Window w;w.open(sel(RFIntel),t);GridIngest::Cache<3> c;
 Set a,b,d;a.add(wifi(1,-50,6)).add(wifi(2,-70,11));b.add(wifi(3,-40,36)).add(wifi(4,-80,40));d.add(wifi(4,-60,44)).add(wifi(5,-65,149));
 HostReply r=reply(q,RFIntel,7);slot(r,11,Wifi2G,7,0x111,2);slot(r,20,Wifi5G,7,0x201,2);slot(r,30,Wifi5G,7,0x301,2);
 assert(GridV2::hostReplyValid(r,q));w.observe(r,t+10,t+10);c.sync(r,w,t+10);
 // Pull out of worker order so slot order != worker order.
 assert(pull(c,r,2,w,t+10,d)&&pull(c,r,0,w,t+10,a)&&pull(c,r,1,w,t+10,b));
 Snapshot list[6];unsigned n=GridCydRecords::entries(c,t+20,WIFI_ROLES,list,6);
 assert(n==3&&list[0].worker==11&&list[1].worker==20&&list[2].worker==30);
 assert(list[0].role==Wifi2G&&list[1].role==Wifi5G&&list[0].slot==1&&list[2].slot==0);
 for(unsigned i=0;i<n;++i)assert(list[i].valid&&list[i].fresh&&list[i].count==2&&list[i].bridge==BRIDGE&&list[i].session==SESSION&&list[i].ageMs==10&&list[i].epoch==7);
 assert(GridCydRecords::entries(c,t+20,BLE_ROLES,list,6)==0);
 assert(GridCydRecords::entries(c,t+20,uint8_t(1u<<(Wifi5G-1)),list,6)==2&&list[0].worker==20);
 assert(GridCydRecords::entries(c,t+20,WIFI_ROLES,list,1)==1);                 // cap honoured
 n=GridCydRecords::entries(c,t+20,WIFI_ROLES,list,6);
 uint8_t raw[GridV2::RECORD_BYTES];
 assert(GridCydRecords::record(c,list[2],1,raw)&&!memcmp(raw,d.r[1].d,GridV2::RECORD_BYTES));
 assert(!GridCydRecords::record(c,list[2],2,raw));                              // past end
 Snapshot forged=list[2];forged.generation^=1;assert(!GridCydRecords::record(c,forged,0,raw));
 forged=list[2];forged.valid=false;assert(!GridCydRecords::record(c,forged,0,raw));

 // Consumer: each survey consumed once; exact union across two 5 GHz workers.
 Cursors<6> cur;KeyUnion<64,6> u;
 assert(drain(c,t+20,WIFI_ROLES,cur,u)==6&&u.count==5);                       // BSSID 4 seen by 20 and 30
 assert(drain(c,t+30,WIFI_ROLES,cur,u)==0);
 // Worker 20 publishes a new survey: only it is read again; its old cursor
 // identity no longer reads (replaced snapshot).
 const Snapshot old20=list[1];
 Set b2;b2.add(wifi(6,-55,36));
 HostReply r2=reply(q,RFIntel,7);slot(r2,11,Wifi2G,7,0x111,2);slot(r2,20,Wifi5G,7,0x202,1);slot(r2,30,Wifi5G,7,0x301,2);
 w.observe(r2,t+40,t+40);c.sync(r2,w,t+40);assert(pull(c,r2,1,w,t+40,b2));
 assert(!GridCydRecords::record(c,old20,0,raw));
 assert(drain(c,t+50,WIFI_ROLES,cur,u)==1&&u.count==6);
 // Freshness and retention boundaries (CYD clock from request write).
 n=GridCydRecords::entries(c,t+10+FRESH_MS,WIFI_ROLES,list,6);assert(n==3&&list[0].fresh&&list[2].fresh);
 n=GridCydRecords::entries(c,t+11+FRESH_MS,WIFI_ROLES,list,6);assert(n==3&&!list[0].fresh&&list[1].fresh&&!list[2].fresh&&list[0].valid);
 c.retire(w,t+11+GridIngest::RETAIN_MS);
 assert(GridCydRecords::entries(c,t+11+GridIngest::RETAIN_MS,WIFI_ROLES,list,6)==1&&list[0].worker==20);
 // Bridge reboot (new session, same worker ids/generations): the window
 // rebinds, everything is retired, and the new survey is read even though its
 // worker/generation/survey ids repeat.
 const uint32_t t2=t+100000;Window w2;w2.open(sel(RFIntel),t2);
 HostReply r3=reply(q,RFIntel,1,0x5E56);slot(r3,11,Wifi2G,1,0x111,2);
 w2.observe(r3,t2+10,t2+10);c.sync(r3,w2,t2+10);assert(!c.count()&&pull(c,r3,0,w2,t2+10,a));
 KeyUnion<64,6> u2;assert(drain(c,t2+20,WIFI_ROLES,cur,u2)==2&&u2.count==2);
 assert(c.consistent());
}

static void cursors(){
 auto snap=[](uint64_t worker,uint64_t survey,uint16_t count){Snapshot s;s.bridge=BRIDGE;s.session=SESSION;s.worker=worker;s.generation=1;s.survey=survey;s.count=count;s.valid=true;return s;};
 Cursors<2> cur;const Snapshot A=snap(1,10,3),B=snap(2,20,3),C=snap(3,30,3);
 Snapshot live[3]={A,B,C};
 Snapshot W=A;W.worker=9;assert(GridCydRecords::same(A,A)&&!GridCydRecords::same(A,W));
 auto* a=cur.at(A,live,2);assert(a&&a->offset==0&&Cursors<2>::pending(a,A));a->offset=3;assert(!Cursors<2>::pending(a,A));
 auto* b=cur.at(B,live,2);assert(b&&b!=a);b->offset=1;
 assert(!cur.at(C,live,3));                       // A and B both live: no cursor stolen
 // A retired from the cache: its cursor survives; the same survey, offered
 // again later, is not consumed twice.
 Snapshot liveB[1]={B};
 assert(cur.at(A,liveB,1)==a&&a->offset==3&&!Cursors<2>::pending(a,A));
 // A new survey from A resets only A.
 const Snapshot A2=snap(1,11,2);assert(cur.at(A2,live,2)==a&&a->offset==0&&Cursors<2>::pending(a,A2)&&b->offset==1);
 // Generation or session change counts as a different snapshot.
 Snapshot A3=A2;A3.generation=2;a->offset=2;assert(cur.at(A3,live,2)==a&&a->offset==0);
 Snapshot A4=A3;A4.session=SESSION+1;a->offset=2;assert(cur.at(A4,live,2)==a&&a->offset==0);
 // A absent from the live list: C may take A's cursor; B keeps its progress.
 Snapshot liveBC[2]={B,C};
 auto* c=cur.at(C,liveBC,2);assert(c==a&&c->offset==0&&c->id.worker==3&&b->offset==1);
 Snapshot bad=C;bad.valid=false;assert(!cur.at(bad,liveBC,2)&&!Cursors<2>::pending(c,bad));
 assert(!Cursors<2>::pending(nullptr,C));
 cur.clear();assert(cur.at(C,liveBC,2)&&!cur.c[1].used);
}

static void ghost(uint32_t t){
 const HostRequest q=req(GhostSignal);Window w;w.open(sel(GhostSignal),t);GridIngest::Cache<3> c;
 Set x,y,z;
 x.add(ble(1,0,-40)).add(ble(2,1,-50)).add(ble(3,0,-60));
 y.add(ble(1,0,-45)).add(ble(1,1,-50)).add(ble(4,0,-70));   // address 1 type 1 is a different device
 z.add(ble(2,1,-30)).add(ble(5,2,-80));
 HostReply r=reply(q,GhostSignal,3);slot(r,11,Ble,3,0x111,3);slot(r,12,Ble,3,0x121,3);slot(r,13,Ble,3,0x131,2);
 assert(GridV2::hostReplyValid(r,q));w.observe(r,t+10,t+10);c.sync(r,w,t+10);
 assert(pull(c,r,0,w,t+10,x)&&pull(c,r,1,w,t+10,y)&&pull(c,r,2,w,t+10,z));
 Snapshot list[6];assert(GridCydRecords::entries(c,t+20,BLE_ROLES,list,6)==3&&GridCydRecords::entries(c,t+20,WIFI_ROLES,list,6)==0);
 Cursors<6> cur;KeyUnion<384,7> mine,ref;
 assert(drain(c,t+20,BLE_ROLES,cur,mine)==8&&mine.count==6);
 assert(c.unite(BLE_ROLES,t+20,ref)==8&&ref.count==mine.count);
 for(size_t i=0;i<ref.count;++i){bool found=false;for(size_t j=0;j<mine.count;++j)found|=!memcmp(ref.keys[i],mine.keys[j],7);assert(found);}
 assert(c.role(Ble,w,t+20).coverage==GridIngest::Fresh&&c.role(Wifi2G,w,t+20).coverage==GridIngest::Disabled);
}

static void names(){
 assert(!strcmp(GridCydRecords::coverageName(GridIngest::Disabled),"OFF")&&!strcmp(GridCydRecords::coverageName(GridIngest::Unmet),"UNMET"));
 assert(!strcmp(GridCydRecords::coverageName(GridIngest::Missing),"MISSING")&&!strcmp(GridCydRecords::coverageName(GridIngest::Stale),"STALE"));
 assert(!strcmp(GridCydRecords::coverageName(GridIngest::Partial),"PARTIAL")&&!strcmp(GridCydRecords::coverageName(GridIngest::Fresh),"FRESH"));
 assert(!strcmp(GridCydRecords::stateName(Offline),"OFFLINE")&&!strcmp(GridCydRecords::stateName(Switching),"SWITCHING"));
 assert(!strcmp(GridCydRecords::stateName(Acquiring),"ACQUIRING")&&!strcmp(GridCydRecords::stateName(Partial),"PARTIAL"));
 assert(!strcmp(GridCydRecords::stateName(Live),"LIVE")&&!strcmp(GridCydRecords::stateName(Stale),"STALE"));
}

int main(){
 for(uint32_t t:{100000u,0xFFFFFFFFu-40000u}){wifiEntries(t);ghost(t);}   // also across millis() wrap
 cursors();names();
 printf("sizeof Cursors<6> = %u B, Snapshot = %u B\n",(unsigned)sizeof(Cursors<6>),(unsigned)sizeof(Snapshot));
 printf("grid_cyd_records_test PASS\n");
 return 0;
}
