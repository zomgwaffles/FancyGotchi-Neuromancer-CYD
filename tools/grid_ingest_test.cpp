// P5.2E host fixture: CYD per-worker survey ingestion, end to end over the
// P5.2B bridge, P5.2C survey store and P5.2D profile window.
// g++ -std=c++11 -Wall -Wextra -Werror tools/grid_ingest_test.cpp -o grid_ingest_test
#include "../include/grid_ingest.h"
#include "../include/grid_survey_store.h"
#include <cassert>
#include <cstdio>
#include <cstring>
#include <cstdlib>
using namespace GridProfile;
using GridScheduler::Idle;using GridScheduler::GridRun;using GridScheduler::RFIntel;using GridScheduler::GhostSignal;
using GridScheduler::Wifi2G;using GridScheduler::Wifi5G;using GridScheduler::Ble;using GridScheduler::roleBit;
using GridV2::HostReply;using GridV2::HostRequest;using GridV2::WorkerSlot;using GridV2::RecordRequest;using GridV2::RecordReply;
using GridIngest::Coverage;using GridIngest::KeyUnion;using GridIngest::WIFI_ROLES;using GridIngest::BLE_ROLES;
static const uint64_t BRIDGE=0xB0,SESSION=0x5E55,CYD=0xC0;

// ---- record bytes in the deployed layouts ----
struct Rec {uint8_t d[GridV2::RECORD_BYTES];};
static Rec wifi(uint8_t id,int8_t rssi,uint8_t ch){
 Rec r{};const uint8_t mac[6]={0x02,0x11,0x22,0x33,0x44,id};memcpy(r.d,mac,6);
 r.d[6]='N';r.d[7]=char('0'+id%10);r.d[39]=uint8_t(rssi);r.d[40]=ch;return r;
}
static Rec ble(uint8_t id,uint8_t type,int8_t rssi){
 Rec r{};const uint8_t mac[6]={id,0x55,0x44,0x33,0x22,0xC1};memcpy(r.d,mac,6);
 r.d[6]=type;r.d[7]=uint8_t(rssi);r.d[11]='B';return r;
}
struct Set {Rec r[16];uint16_t n=0;Set& add(const Rec& x){r[n++]=x;return *this;}};
static Selection sel(GridScheduler::Profile p,bool bleOn=true){Selection s;s.profile=p;s.gridBle=bleOn;return s;}
// Caller side of the cache's memory contract (as fg_dualcore.cpp does it):
// reap and free parked buffers, allocate bytesFor() outside the "lock",
// hand it to begin(); keep it on refusal and free it. Counts for leak checks.
static long liveAllocs=0;
template<unsigned N> static unsigned reapAll(GridIngest::Cache<N>& c){
 uint8_t* dead[GridIngest::Cache<N>::Graves];const unsigned n=c.reap(dead,GridIngest::Cache<N>::Graves);
 for(unsigned k=0;k<n;++k){free(dead[k]);--liveAllocs;}
 return n;
}
template<unsigned N> static bool start(GridIngest::Cache<N>& c,const GridV2::HostReply& r,unsigned i,const GridProfile::Window& w,uint32_t sentAt){
 reapAll(c);
 const size_t b=GridIngest::Cache<N>::bytesFor(r,i);uint8_t* m=b?(uint8_t*)malloc(b):nullptr;
 if(m)++liveAllocs;
 if(c.begin(r,i,w,sentAt,m))return true;
 if(m){free(m);--liveAllocs;}
 return false;
}
static Coverage cov(const GridIngest::CydCache& c,GridScheduler::Role role,const Window& w,uint32_t now){return c.role(role,w,now).coverage;}

static void records(){
 using GridIngest::recordValid;
 assert(recordValid(Wifi2G,wifi(1,-60,6).d)&&!recordValid(Wifi5G,wifi(1,-60,6).d));
 assert(recordValid(Wifi5G,wifi(1,-60,36).d)&&!recordValid(Wifi2G,wifi(1,-60,36).d));
 assert(recordValid(Wifi2G,wifi(1,0,14).d)&&recordValid(Wifi5G,wifi(1,-1,177).d));
 Rec x=wifi(1,-60,6);x.d[0]|=1;assert(!recordValid(Wifi2G,x.d));         // multicast BSSID
 x=wifi(1,-60,6);memset(x.d,0,6);assert(!recordValid(Wifi2G,x.d));      // zero BSSID
 x=wifi(1,-60,6);x.d[38]='X';assert(!recordValid(Wifi2G,x.d));          // SSID not terminated
 assert(!recordValid(Wifi2G,wifi(1,1,6).d)&&!recordValid(Wifi2G,wifi(1,-60,0).d)&&!recordValid(Wifi5G,wifi(1,-60,178).d));
 assert(recordValid(Ble,ble(1,3,-70).d)&&!recordValid(Ble,ble(1,4,-70).d)&&!recordValid(Ble,ble(1,0,5).d));
 x=ble(1,0,-70);x.d[8]=4;assert(!recordValid(Ble,x.d));                 // unknown flags
 x=ble(1,0,-70);x.d[35]='Z';assert(!recordValid(Ble,x.d));              // name not terminated
 x=ble(1,0,-70);memset(x.d,0,6);assert(!recordValid(Ble,x.d));
 assert(!recordValid(GridScheduler::Standby,wifi(1,-60,6).d)&&!recordValid(4,ble(1,0,-70).d));
 assert(GridIngest::keyBytes(Ble)==7&&GridIngest::keyBytes(Wifi2G)==6&&GridIngest::keyBytes(Wifi5G)==6);
 KeyUnion<2,7> u;const Rec a=ble(1,0,-1),b=ble(1,1,-1),c=ble(2,0,-1);
 assert(u.add(a.d)&&!u.add(a.d)&&u.add(b.d)&&!u.add(c.d)&&u.overflow&&u.count==2);
 u.clear();assert(!u.count&&!u.overflow);
 printf("sizeof CydCache (3 slots, buffers sized per survey) = %u B; Cache<6> = %u B; full worst case %u B\n",(unsigned)sizeof(GridIngest::CydCache),(unsigned)sizeof(GridIngest::Cache<6>),(unsigned)(GridIngest::CydCache::Buffers*GridV2::RECORD_CAP*GridV2::RECORD_BYTES));
}

// ---- end to end over GridLease::Bridge + GridSurvey store ----
static GridSurvey::BridgeStore store;
static GridIngest::CydCache cache;
static Inputs tool(uint8_t windowPage){Inputs in;in.program=programForWindow(windowPage);return in;}
static Inputs rfProgram(){Inputs in;in.program=ProgRfIntel;return in;}   // no CYD page since 2026-12-04
struct Sim {
 GridLease::Bridge bridge;GridLease::Node n[3];const uint64_t ids[3]={11,12,13};
 Controller ctl;uint64_t challenge=0x100,surveyId=0x1000;HostRequest q;HostReply r;uint32_t sentAt=0;
 void renewAll(uint32_t t){
  for(unsigned i=0;i<3;++i){
   n[i].expire(t);
   const GridLease::Reply m=bridge.worker(ids[i],GridScheduler::All,n[i].role,n[i].generation,n[i].epoch,t);
   GridV2::JobReply j;j.status=m.status;j.role=m.role;j.profile=m.profile;j.generation=m.generation;j.epoch=m.epoch;j.leaseMs=m.leaseMs;
   n[i].apply(j,t);
  }
  store.sync(bridge,t);
 }
 // One authenticated CYD connection at t: poll, window, cache sync.
 const HostReply& poll(uint32_t t){
  q=HostRequest{};q.bridge=BRIDGE;q.controller=CYD;q.session=SESSION;q.challenge=++challenge;q.nonce=challenge*3;ctl.request(q);
  bridge.host(CYD,GridScheduler::Profile(q.profile),(q.flags&GridV2::HostGridBle)!=0,t);store.sync(bridge,t);
  r=HostReply{};r.bridge=q.bridge;r.controller=q.controller;r.session=q.session;r.challenge=q.challenge;r.nonce=q.nonce;
  bridge.fill(r);store.fill(r,t);assert(GridV2::hostReplyValid(r,q));
  sentAt=t;ctl.window.observe(r,t,t);ctl.poller.sent(t,0);cache.sync(r,ctl.window,t);assert(cache.consistent());
  return r;
 }
 // Pull one reply slot through the real bridge record pages.
 GridIngest::Result pullSlot(unsigned i,uint32_t t,unsigned maxPages=999){
  assert(start(cache,r,i,ctl.window,sentAt));const WorkerSlot& s=r.workers[i];
  for(uint16_t off=0,pages=0;off<s.records&&pages<maxPages;++pages){
   RecordRequest rq;rq.bridge=q.bridge;rq.controller=q.controller;rq.session=q.session;rq.hostNonce=q.nonce;
   rq.worker=s.worker;rq.survey=s.survey;rq.generation=s.generation;rq.offset=off;rq.nonce=0x900+off;
   assert(GridV2::recordRequestValid(rq,q));
   RecordReply p;assert(store.page(rq,bridge,t,p)&&GridV2::recordReplyValid(p,rq,s));
   const GridIngest::Result x=cache.page(p);assert(cache.consistent());
   if(x!=GridIngest::Ok)return x;
   off=uint16_t(off+p.count);
  }
  const GridIngest::Result f=cache.finish();assert(cache.consistent());return f;
 }
 // Pull everything plan() offers in this connection; returns commits.
 unsigned pullAll(uint32_t t){
  unsigned committed=0;uint8_t tried=0;int i;
  while((i=cache.plan(r,ctl.window,sentAt,t,tried))>=0){tried|=uint8_t(1u<<i);if(pullSlot(unsigned(i),t)==GridIngest::Committed)++committed;}
  return committed;
 }
 int idx(GridScheduler::Role role,int skip=-1) const {for(unsigned i=0;i<3;++i)if(n[i].role==role&&int(i)!=skip)return int(i);return -1;}
 int slotOf(uint64_t worker) const {for(unsigned i=0;i<r.workerCount;++i)if(r.workers[i].worker==worker)return int(i);return -1;}
 uint64_t upload(unsigned i,const Set& set,uint32_t t,uint8_t truncated=0){
  const uint64_t id=++surveyId;
  for(uint16_t off=0;;){
   GridV2::SurveyUpload p;p.role=n[i].role;p.node=ids[i];p.session=SESSION;p.jobNonce=7;p.survey=id;p.nonce=id*16+off;
   p.generation=n[i].generation;p.epoch=n[i].epoch;p.scanMs=1200;p.total=set.n;p.offset=off;p.truncated=truncated;
   const unsigned rem=set.n-off;p.count=uint8_t(rem<3?rem:3);
   for(unsigned k=0;k<p.count;++k)memcpy(p.data[k],set.r[off+k].d,GridV2::RECORD_BYTES);
   assert(GridV2::uploadValid(p)&&bridge.uploadAllowed(p.node,p.role,p.generation,t));
   const auto a=store.upload(p,t);assert(a.result==GridSurvey::Accepted||a.result==GridSurvey::Published);
   if(a.complete)return id;
   off=a.next;
  }
 }
 const GridIngest::Meta* metaOf(uint64_t worker) const {for(unsigned i=0;i<3;++i){const auto* m=cache.meta(i);if(m&&m->worker==worker)return m;}return nullptr;}
 int cacheSlotOf(uint64_t worker) const {for(unsigned i=0;i<3;++i){const auto* m=cache.meta(i);if(m&&m->worker==worker)return int(i);}return -1;}
};

static void endToEnd(){
 Sim s;uint32_t t=50000;s.bridge.begin(t);store.clear();cache.clear();
 s.ctl.begin(tool(2),t);s.renewAll(t+100);s.poll(t+200);
 t+=GridLease::GUARD_MS;s.renewAll(t);s.poll(t);s.renewAll(t+100);s.poll(t+200);
 // Open RF INTEL; workers move to 1/2/0 and acknowledge.
 t+=1000;assert(s.ctl.update(rfProgram(),t));cache.retire(s.ctl.window,t);
 s.poll(t+2000);s.renewAll(t+2100);s.renewAll(t+2150);s.poll(t+2200);
 const int w2=s.idx(Wifi2G),a5=s.idx(Wifi5G),b5=s.idx(Wifi5G,a5);
 assert(w2>=0&&a5>=0&&b5>=0&&s.idx(Ble)<0);
 assert(cov(cache,Wifi2G,s.ctl.window,t+2200)==GridIngest::Missing&&cov(cache,Ble,s.ctl.window,t+2200)==GridIngest::Disabled);
 // Three surveys; the two 5 GHz collectors overlap on BSSIDs 11 and 12.
 Set s2;s2.add(wifi(1,-70,1)).add(wifi(2,-60,6)).add(wifi(3,-50,11));
 Set sa;sa.add(wifi(10,-80,36)).add(wifi(11,-40,40)).add(wifi(12,-65,44));
 Set sb;sb.add(wifi(11,-45,40)).add(wifi(12,-30,44)).add(wifi(13,-90,149)).add(wifi(15,-88,153));
 s.upload(unsigned(w2),s2,t+3000);s.upload(unsigned(a5),sa,t+3100);s.upload(unsigned(b5),sb,t+3200);
 t+=3500;s.poll(t);assert(s.ctl.window.state(t)==Live);
 assert(s.pullAll(t)==3&&cache.count()==3&&cache.plan(s.r,s.ctl.window,s.sentAt,t,0)<0); // nothing left to pull
 auto r2=cache.role(Wifi2G,s.ctl.window,t),r5=cache.role(Wifi5G,s.ctl.window,t),rb=cache.role(Ble,s.ctl.window,t);
 assert(r2.coverage==GridIngest::Fresh&&r2.assigned==1&&r2.snapshots==1&&r2.records==3);
 assert(r5.coverage==GridIngest::Fresh&&r5.assigned==2&&r5.snapshots==2&&r5.fresh==2&&r5.records==7);
 assert(rb.coverage==GridIngest::Disabled&&!rb.assigned&&!rb.snapshots);
 KeyUnion<384,6> wu;assert(cache.unite(WIFI_ROLES,t,wu)==10&&wu.count==8&&!wu.overflow);  // exact BSSID union
 KeyUnion<128,7> bu;assert(cache.unite(BLE_ROLES,t,bu)==0&&!bu.count);
 KeyUnion<384,6> only5;cache.unite(roleBit(Wifi5G),t,only5);assert(only5.count==5);
 uint8_t top[GridV2::RECORD_BYTES];assert(cache.strongest(t,top)&&top[5]==12&&int8_t(top[39])==-30&&top[40]==44);
 // A new 5 GHz survey from worker a: the old snapshot stays readable until
 // the new one is complete, then identity-checked reads of the old one fail.
 const auto oldA=*s.metaOf(s.ids[a5]);const int ca=s.cacheSlotOf(s.ids[a5]);
 Set sa2;sa2.add(wifi(10,-81,36)).add(wifi(14,-55,52)).add(wifi(16,-60,56)).add(wifi(17,-61,60));
 s.upload(unsigned(a5),sa2,t+1000);t+=1500;s.poll(t);
 assert(cache.plan(s.r,s.ctl.window,s.sentAt,t,0)==s.slotOf(s.ids[a5]));
 uint8_t raw[GridV2::RECORD_BYTES];
 assert(s.pullSlot(unsigned(s.slotOf(s.ids[a5])),t,1)==GridIngest::Incomplete);       // connection lost after one page
 assert(cache.record(unsigned(ca),oldA,0,raw)&&raw[5]==10&&int8_t(raw[39])==-80);      // previous snapshot intact
 assert(s.pullAll(t)==1&&!cache.record(unsigned(ca),oldA,0,raw));
 const auto newA=*s.metaOf(s.ids[a5]);assert(newA.records==4&&cache.record(unsigned(s.cacheSlotOf(s.ids[a5])),newA,1,raw)&&raw[5]==14);
 wu.clear();cache.unite(WIFI_ROLES,t,wu);assert(wu.count==11);                         // 1,2,3 + a 10,14,16,17 + b 11,12,13,15
 // Faulty surveys are discarded whole; the previous snapshot stays.
 Set dup;dup.add(wifi(4,-50,1)).add(wifi(5,-50,6)).add(wifi(6,-50,11)).add(wifi(4,-49,1));
 s.upload(unsigned(w2),dup,t+100);t+=200;s.poll(t);
 assert(s.pullSlot(unsigned(s.slotOf(s.ids[w2])),t)==GridIngest::Duplicate&&cache.counters().duplicate==1);
 Set wrongBand;wrongBand.add(wifi(7,-50,1)).add(wifi(8,-50,36));
 s.upload(unsigned(w2),wrongBand,t+100);t+=200;s.poll(t);
 assert(s.pullSlot(unsigned(s.slotOf(s.ids[w2])),t)==GridIngest::Invalid&&cache.counters().invalid==1);
 assert(s.metaOf(s.ids[w2])->records==3&&!cache.pulling());
 // Aging: Fresh up to FRESH_MS after bridge receipt, then Stale, then retired.
 const uint32_t rx2=s.metaOf(s.ids[w2])->receivedAt;
 assert(cov(cache,Wifi2G,s.ctl.window,rx2+FRESH_MS)==GridIngest::Fresh&&cov(cache,Wifi2G,s.ctl.window,rx2+FRESH_MS+1)==GridIngest::Stale);
 KeyUnion<384,6> u2;assert(cache.unite(roleBit(Wifi2G),rx2+FRESH_MS,u2)==3&&cache.freshMask(rx2+FRESH_MS)&roleBit(Wifi2G));
 u2.clear();assert(cache.unite(roleBit(Wifi2G),rx2+FRESH_MS+1,u2)==0&&!u2.count&&!(cache.freshMask(rx2+FRESH_MS+1)&roleBit(Wifi2G)));
 cache.retire(s.ctl.window,rx2+GridV2::RETAIN_MS);assert(s.metaOf(s.ids[w2]));
 cache.retire(s.ctl.window,rx2+GridV2::RETAIN_MS+1);assert(!s.metaOf(s.ids[w2])&&cache.count()==2);
 assert(cov(cache,Wifi2G,s.ctl.window,rx2+GridV2::RETAIN_MS+1)==GridIngest::Missing);
 // Open GHOST SIGNAL: the RF INTEL window closes, every Wi-Fi snapshot leaves.
 t=rx2+GridV2::RETAIN_MS+10;assert(s.ctl.update(tool(16),t));cache.retire(s.ctl.window,t);assert(!cache.count());
 assert(cov(cache,Ble,s.ctl.window,t)==GridIngest::Missing&&cov(cache,Wifi5G,s.ctl.window,t)==GridIngest::Disabled);
 s.renewAll(t);s.poll(t+500);s.renewAll(t+600);s.renewAll(t+650);s.poll(t+700);
 assert(s.idx(Wifi2G)<0&&s.idx(Wifi5G)<0&&s.idx(Ble)>=0);
 const int bx=s.idx(Ble),by=s.idx(Ble,bx);assert(by>=0);
 // Same address with a different address type is a different device.
 Set bxs;bxs.add(ble(1,0,-50)).add(ble(1,1,-55)).add(ble(2,0,-60));
 Set bys;bys.add(ble(1,0,-52)).add(ble(3,2,-70));
 s.upload(unsigned(bx),bxs,t+800);s.upload(unsigned(by),bys,t+850);t+=1000;s.poll(t);
 assert(s.pullAll(t)>=2);
 assert(cov(cache,Ble,s.ctl.window,t)==GridIngest::Fresh&&cache.role(Ble,s.ctl.window,t).fresh>=2);
 bu.clear();cache.unite(BLE_ROLES,t,bu);assert(bu.count==4);
 wu.clear();assert(cache.unite(WIFI_ROLES,t,wu)==0&&!cache.strongest(t,raw));
 // Truncated survey: role is Partial, not Fresh.
 Set bt;bt.add(ble(9,0,-40));s.upload(unsigned(bx),bt,t+100,1);t+=200;s.poll(t);s.pullAll(t);
 assert(cov(cache,Ble,s.ctl.window,t)==GridIngest::Partial);
 // Bridge reboot that the window has not rebound to yet (new session, same
 // worker ids and generation numbers): the session alone retires snapshots.
 GridV2::HostReply rs=s.r;rs.session=SESSION+1;rs.effectiveProfile=Idle;
 s.ctl.window.observe(rs,t+5,t+5);assert(s.ctl.window.state(t+5)==Switching&&cache.count());
 cache.sync(rs,s.ctl.window,t+5);assert(!cache.count());
 // Bridge reboot: new session; nothing from the old session survives.
 GridV2::HostReply rb2=s.r;rb2.session=SESSION+1;for(unsigned i=0;i<rb2.workerCount;++i)rb2.workers[i]=WorkerSlot{};rb2.workerCount=0;
 cache.sync(rb2,s.ctl.window,t+10);assert(!cache.count());
 assert(cache.counters().committed>=7&&cache.consistent());
}

// ---- synthetic replies and pages for edge cases ----
static HostRequest req(GridScheduler::Profile p,bool bleOn=true){
 HostRequest q;q.bridge=BRIDGE;q.controller=CYD;q.session=SESSION;q.challenge=5;q.nonce=6;q.profile=p;q.flags=bleOn?GridV2::HostGridBle:0;return q;
}
static HostReply reply(const HostRequest& q,GridScheduler::Profile effective,bool bleOn,uint32_t epoch,uint64_t session=SESSION){
 HostReply r;r.bridge=q.bridge;r.controller=q.controller;r.session=session;r.challenge=q.challenge;r.nonce=q.nonce;
 r.desiredProfile=q.profile;r.effectiveProfile=effective;r.epoch=epoch;r.flags=(bleOn?GridV2::HostGridBle:0)|GridV2::HostSettled;return r;
}
static void slot(HostReply& r,uint64_t worker,GridScheduler::Role role,uint32_t epoch,uint32_t ageMs,uint64_t survey,uint16_t records,uint32_t generation=0){
 WorkerSlot& w=r.workers[r.workerCount++];w.worker=worker;w.generation=generation?generation:uint32_t(worker);w.role=role;w.capabilities=GridScheduler::All;
 w.flags=GridV2::SlotAcked|GridV2::SlotComplete;w.survey=survey;w.surveyEpoch=epoch;w.ageMs=ageMs;w.records=records;
}
template<unsigned N> static GridIngest::Result pull(GridIngest::Cache<N>& c,const HostReply& r,unsigned i,const Window& w,uint32_t sentAt,const Set& set,uint32_t age=0){
 if(!start(c,r,i,w,sentAt))return GridIngest::Idle;
 const WorkerSlot& s=r.workers[i];
 for(uint16_t off=0;off<s.records;){
  RecordReply p;p.role=s.role;p.bridge=r.bridge;p.controller=r.controller;p.session=r.session;p.hostNonce=r.nonce;p.worker=s.worker;p.survey=s.survey;
  p.nonce=77;p.generation=s.generation;p.ageMs=age;p.offset=off;p.total=s.records;p.truncated=(s.flags&GridV2::SlotTruncated)?1:0;
  const unsigned rem=s.records-off;p.count=uint8_t(rem<3?rem:3);
  for(unsigned k=0;k<p.count;++k)memcpy(p.data[k],set.r[off+k].d,GridV2::RECORD_BYTES);
  const GridIngest::Result x=c.page(p);if(x!=GridIngest::Ok)return x;
  off=uint16_t(off+p.count);
 }
 return c.finish();
}
static void edges(){
 Set w2;w2.add(wifi(1,-60,6));Set w5;w5.add(wifi(2,-60,36));Set w5b;w5b.add(wifi(3,-60,40));Set bl;bl.add(ble(1,0,-60));
 for(uint32_t t:{100000u,0xFFFFFFFFu-20000u}){                       // also across millis() wrap
  const HostRequest q=req(RFIntel);
  // Generation fence and admission.
  {
   Window w;w.open(sel(RFIntel),t);GridIngest::Cache<3> c;
   HostReply r=reply(q,RFIntel,true,9);slot(r,11,Wifi2G,9,0,111,1);slot(r,12,Wifi5G,9,0,121,1);
   assert(GridV2::hostReplyValid(r,q));w.observe(r,t+100,t+100);c.sync(r,w,t+100);
   assert(pull(c,r,0,w,t+100,w2)==GridIngest::Committed&&pull(c,r,1,w,t+100,w5)==GridIngest::Committed&&c.count()==2);
   {HostReply rr=reply(q,RFIntel,true,9);slot(rr,11,Wifi2G,9,0,117,1);slot(rr,12,Wifi5G,9,0,121,1);   // 11 refreshes, one slot free
    w.observe(rr,t+150,t+150);c.sync(rr,w,t+150);assert(c.plan(rr,w,t+150,t+150,0)==0);
    assert(pull(c,rr,0,w,t+150,w2)==GridIngest::Committed&&c.count()==2&&c.plan(rr,w,t+150,t+150,0)<0);
    unsigned own=0;for(unsigned k=0;k<3;++k)own+=c.meta(k)&&c.meta(k)->worker==11;assert(own==1);}
   HostReply g=reply(q,RFIntel,true,9);slot(g,11,Wifi2G,9,0,111,1);slot(g,12,Wifi5G,9,0,121,1,99); // worker 12 reassigned
   w.observe(g,t+200,t+200);c.sync(g,w,t+200);assert(c.count()==1&&c.role(Wifi5G,w,t+200).coverage==GridIngest::Missing);
   HostReply gone=reply(q,RFIntel,true,9);slot(gone,12,Wifi5G,9,0,121,1,99);                  // worker 11 left
   w.observe(gone,t+300,t+300);c.sync(gone,w,t+300);assert(!c.count());
   // A survey received before the window opened is never admitted.
   Window late;late.open(sel(RFIntel),t+1000);HostReply r2=reply(q,RFIntel,true,9);slot(r2,11,Wifi2G,9,50,112,1);
   late.observe(r2,t+1040,t+1040);GridIngest::Cache<3> c2;c2.sync(r2,late,t+1040);
   assert(c2.plan(r2,late,t+1040,t+1040,0)<0&&!start(c2,r2,0,late,t+1040));
   // Page faults: wrong offset, wrong survey, regressing bridge age; nothing published.
   HostReply r3=reply(q,RFIntel,true,9);slot(r3,11,Wifi2G,9,0,113,4);w.observe(r3,t+400,t+400);
   Set four;four.add(wifi(1,-1,1)).add(wifi(2,-1,1)).add(wifi(3,-1,1)).add(wifi(4,-1,1));
   assert(start(c,r3,0,w,t+400));RecordReply p;p.role=Wifi2G;p.bridge=BRIDGE;p.session=SESSION;p.worker=11;p.survey=113;p.generation=11;p.total=4;p.count=3;p.ageMs=500;
   for(unsigned k=0;k<3;++k)memcpy(p.data[k],four.r[k].d,GridV2::RECORD_BYTES);
   RecordReply bad=p;bad.offset=3;bad.count=1;assert(c.page(bad)==GridIngest::Mismatch&&!c.pulling());
   assert(start(c,r3,0,w,t+400));bad=p;bad.survey=114;assert(c.page(bad)==GridIngest::Mismatch);
   assert(start(c,r3,0,w,t+400)&&c.page(p)==GridIngest::Ok);
   RecordReply p2=p;p2.offset=3;p2.count=1;p2.ageMs=499;memcpy(p2.data[0],four.r[3].d,GridV2::RECORD_BYTES);
   assert(c.page(p2)==GridIngest::Mismatch&&!c.count()&&c.page(p2)==GridIngest::Idle&&c.finish()==GridIngest::Idle);
   // A pull whose worker publishes a newer survey mid-pull is abandoned at sync.
   assert(start(c,r3,0,w,t+400)&&c.page(p)==GridIngest::Ok);
   HostReply r4=reply(q,RFIntel,true,9);slot(r4,11,Wifi2G,9,0,115,1);w.observe(r4,t+450,t+450);c.sync(r4,w,t+450);
   assert(!c.pulling()&&c.consistent());
   // Empty survey publishes with zero records and counts as fresh coverage.
   HostReply r5=reply(q,RFIntel,true,9);slot(r5,11,Wifi2G,9,0,116,0);w.observe(r5,t+460,t+460);c.sync(r5,w,t+460);
   Set none;assert(pull(c,r5,0,w,t+460,none)==GridIngest::Committed&&c.role(Wifi2G,w,t+460).coverage==GridIngest::Fresh);
  }
  // Profile-disabled vs unmet vs missing.
  {
   Window w;w.open(sel(GridRun,false),t);GridIngest::Cache<3> c;
   assert(c.role(Ble,w,t).coverage==GridIngest::Disabled&&c.role(Wifi2G,w,t).coverage==GridIngest::Missing);
   Window u;u.open(sel(GridRun),t);const HostRequest qu=req(GridRun);HostReply ru=reply(qu,GridRun,true,7);
   slot(ru,11,Wifi2G,7,0,211,1);slot(ru,12,Wifi5G,7,0,221,1);ru.unmetMask=roleBit(Ble);
   assert(GridV2::hostReplyValid(ru,qu));u.observe(ru,t+10,t+10);c.sync(ru,u,t+10);
   assert(c.role(Ble,u,t+10).coverage==GridIngest::Unmet&&c.role(Wifi2G,u,t+10).coverage==GridIngest::Missing);
   assert(c.role(Wifi2G,u,t+10).assigned==1&&c.role(Ble,u,t+10).assigned==0);
  }
  // Fewer cache slots than workers: missing roles first, no churn, eviction.
  {
   Window w;w.open(sel(RFIntel),t);GridIngest::Cache<2> c;
   HostReply r=reply(q,RFIntel,true,9);slot(r,11,Wifi2G,9,0,311,1);slot(r,12,Wifi5G,9,0,321,1);slot(r,13,Wifi5G,9,0,331,1);
   w.observe(r,t+100,t+100);c.sync(r,w,t+100);
   int i=c.plan(r,w,t+100,t+100,0);assert(i==0);assert(pull(c,r,0,w,t+100,w2)==GridIngest::Committed); // 2G, 5G both missing: rotation from 0
   i=c.plan(r,w,t+100,t+100,0);assert(i==1);assert(pull(c,r,1,w,t+100,w5)==GridIngest::Committed);
   assert(c.plan(r,w,t+100,t+100,0)<0);                               // 13 would evict a fresh snapshot of a covered role
   HostReply r2=reply(q,RFIntel,true,9);slot(r2,11,Wifi2G,9,0,312,1);slot(r2,12,Wifi5G,9,0,321,1);slot(r2,13,Wifi5G,9,0,331,1);
   const uint32_t late=t+100+FRESH_MS+1;w.observe(r2,late,late);c.sync(r2,w,late);
   i=c.plan(r2,w,late,late,0);assert(i==0||i==2);                     // both roles stale -> missing; rotation decides
   const uint8_t tried=uint8_t(1u<<i);assert(pull(c,r2,unsigned(i),w,late,i==0?w2:w5b)==GridIngest::Committed);
   i=c.plan(r2,w,late,late,tried);assert(i==(tried==1?2:0));
   assert(pull(c,r2,unsigned(i),w,late,i==0?w2:w5b)==GridIngest::Committed);
   assert(c.count()==2&&c.counters().evicted==1);                    // 13 evicted 12 (same role, older)
   bool has13=false,has12=false;for(unsigned k=0;k<2;++k){const auto* m=c.meta(k);has13|=m&&m->worker==13;has12|=m&&m->worker==12;}
   assert(has13&&!has12&&c.consistent());
   // One slot: a different missing role cannot displace the only snapshot.
   GridIngest::Cache<1> one;Window w1;w1.open(sel(RFIntel),t);HostReply r1=reply(q,RFIntel,true,9);
   slot(r1,11,Wifi2G,9,0,411,1);slot(r1,12,Wifi5G,9,0,421,1);w1.observe(r1,t+100,t+100);one.sync(r1,w1,t+100);
   assert(pull(one,r1,0,w1,t+100,w2)==GridIngest::Committed);
   assert(one.plan(r1,w1,t+100,t+100,0)<0&&!start(one,r1,1,w1,t+100)&&one.count()==1);
  }
  // Missing role beats a later-rotated worker of a covered role; tried is honoured.
  {
   Window w;w.open(sel(RFIntel),t);GridIngest::Cache<3> c;
   HostReply r=reply(q,RFIntel,true,9);slot(r,11,Wifi2G,9,0,611,1);slot(r,12,Wifi5G,9,0,621,1);slot(r,13,Wifi5G,9,0,631,1);
   w.observe(r,t+10,t+10);c.sync(r,w,t+10);
   assert(c.plan(r,w,t+10,t+10,0)==0&&c.plan(r,w,t+10,t+10,1)==1&&c.plan(r,w,t+10,t+10,3)==2&&c.plan(r,w,t+10,t+10,7)<0);
   assert(pull(c,r,1,w,t+10,w5)==GridIngest::Committed);             // rotation now starts at 13
   assert(c.plan(r,w,t+10,t+10,0)==0);                                // 2G missing (rank 3) beats 13 (rank 2)
   // Rotation breaks exact ties: 13 and 11 both unheld after pulling 12.
   GridIngest::Cache<3> d;Window wg;wg.open(sel(GhostSignal),t);const HostRequest qg=req(GhostSignal);
   HostReply g=reply(qg,GhostSignal,true,3);slot(g,11,Ble,3,0,711,1);slot(g,12,Ble,3,0,721,1);slot(g,13,Ble,3,0,731,1);
   wg.observe(g,t+10,t+10);d.sync(g,wg,t+10);assert(pull(d,g,1,wg,t+10,bl)==GridIngest::Committed);
   assert(d.plan(g,wg,t+10,t+10,0)==2);
   // Two cache slots, both 5 GHz; a missing 2.4 GHz survey evicts the older 5 GHz one.
   GridIngest::Cache<2> e;HostReply f=reply(q,RFIntel,true,9);slot(f,11,Wifi2G,9,0,811,1);slot(f,12,Wifi5G,9,0,821,1);slot(f,13,Wifi5G,9,0,831,1);
   w.observe(f,t+20,t+20);e.sync(f,w,t+20);assert(pull(e,f,1,w,t+20,w5)==GridIngest::Committed);
   w.observe(f,t+900,t+900);e.sync(f,w,t+900);assert(pull(e,f,2,w,t+900,w5b)==GridIngest::Committed);
   assert(e.plan(f,w,t+900,t+900,0)==0&&pull(e,f,0,w,t+900,w2)==GridIngest::Committed);
   bool k12=false,k13=false;for(unsigned k=0;k<2;++k){k12|=e.meta(k)&&e.meta(k)->worker==12;k13|=e.meta(k)&&e.meta(k)->worker==13;}
   assert(!k12&&k13&&e.counters().evicted==1);
  }
  // Oldest snapshot first among staffed roles; ties rotate.
  {
   Window w;w.open(sel(GhostSignal),t);GridIngest::Cache<3> c;const HostRequest qg=req(GhostSignal);
   HostReply r=reply(qg,GhostSignal,true,3);slot(r,11,Ble,3,0,511,1);slot(r,12,Ble,3,0,521,1);slot(r,13,Ble,3,0,531,1);
   w.observe(r,t+10,t+10);c.sync(r,w,t+10);
   assert(c.plan(r,w,t+10,t+10,0)==0);pull(c,r,0,w,t+10,bl);
   assert(c.plan(r,w,t+10,t+10,0)==1);pull(c,r,1,w,t+10,bl);
   w.observe(r,t+2000,t+2000);
   assert(c.plan(r,w,t+2000,t+2000,0)==2);pull(c,r,2,w,t+2000,bl);     // 13 received later than 11
   HostReply r2=reply(qg,GhostSignal,true,3);slot(r2,11,Ble,3,0,512,1);slot(r2,12,Ble,3,0,522,1);slot(r2,13,Ble,3,0,532,1);
   // Refresh 12 first at a later time, so 11 becomes the oldest held snapshot.
   w.observe(r2,t+5000,t+5000);c.sync(r2,w,t+5000);assert(pull(c,r2,1,w,t+5000,bl)==GridIngest::Committed);
   assert(c.plan(r2,w,t+5000,t+5000,0)==0);                           // 11 (oldest) before 13, though rotation starts at 13
   bool fresh13=false;for(unsigned k=0;k<3;++k)if(c.meta(k)&&c.meta(k)->worker==13)fresh13=c.fresh(k,t+5000);
   assert(fresh13&&c.role(Ble,w,t+5000).snapshots==3&&c.role(Ble,w,t+5000).newestAgeMs==0);
  }
 }
}

// Memory contract: buffers sized to the survey, never freed under the lock,
// parked and reaped; begin() refuses while anything is parked; nothing leaks.
static void memory(){
 const uint32_t t=200000;const HostRequest q=req(RFIntel);
 Set w2;w2.add(wifi(1,-60,6)).add(wifi(2,-61,6));Set w5;w5.add(wifi(3,-60,36));Set none;
 liveAllocs=0;
 {
  Window w;w.open(sel(RFIntel),t);GridIngest::Cache<3> c;
  HostReply r=reply(q,RFIntel,true,9);slot(r,11,Wifi2G,9,0,111,2);slot(r,12,Wifi5G,9,0,121,1);slot(r,13,Wifi5G,9,0,131,0);
  w.observe(r,t+10,t+10);c.sync(r,w,t+10);
  assert(GridIngest::Cache<3>::bytesFor(r,0)==2*GridV2::RECORD_BYTES&&GridIngest::Cache<3>::bytesFor(r,2)==0&&GridIngest::Cache<3>::bytesFor(r,9)==0);
  // A survey with records needs a buffer; an empty one does not.
  assert(!c.begin(r,0,w,t+10,nullptr)&&!c.pulling());
  assert(pull(c,r,0,w,t+10,w2)==GridIngest::Committed&&pull(c,r,1,w,t+10,w5)==GridIngest::Committed&&pull(c,r,2,w,t+10,none)==GridIngest::Committed);
  assert(c.count()==3&&c.held()==3*GridV2::RECORD_BYTES&&liveAllocs==2&&!c.parked()&&c.consistent());
  // Refresh 11: the old buffer is parked, not freed, until reaped.
  HostReply r2=reply(q,RFIntel,true,9);slot(r2,11,Wifi2G,9,0,112,1);slot(r2,12,Wifi5G,9,0,121,1);slot(r2,13,Wifi5G,9,0,131,0);
  w.observe(r2,t+20,t+20);c.sync(r2,w,t+20);
  assert(pull(c,r2,0,w,t+20,w2)==GridIngest::Committed&&c.parked()==1&&liveAllocs==3&&c.held()==2*GridV2::RECORD_BYTES&&c.consistent());
  // Parked buffers block begin() until reaped (caller frees outside the lock).
  uint8_t* extra=(uint8_t*)malloc(GridV2::RECORD_BYTES);
  HostReply r3=reply(q,RFIntel,true,9);slot(r3,11,Wifi2G,9,0,113,1);slot(r3,12,Wifi5G,9,0,121,1);slot(r3,13,Wifi5G,9,0,131,0);
  w.observe(r3,t+30,t+30);c.sync(r3,w,t+30);
  assert(!c.begin(r3,0,w,t+30,extra)&&!c.pulling());free(extra);
  assert(reapAll(c)==1&&liveAllocs==2&&!c.parked());
  // An aborted pull parks its buffer; a fault never frees a published one.
  assert(start(c,r3,0,w,t+30)&&liveAllocs==3);
  RecordReply bad;bad.role=Wifi2G;bad.bridge=BRIDGE;bad.session=SESSION;bad.worker=11;bad.survey=999;bad.generation=11;bad.total=1;bad.count=1;
  memcpy(bad.data[0],w2.r[0].d,GridV2::RECORD_BYTES);
  assert(c.page(bad)==GridIngest::Mismatch&&c.parked()==1&&c.count()==3&&c.consistent());
  // Worker 12 leaves and 11 changes generation: both snapshots parked.
  HostReply r4=reply(q,RFIntel,true,9);slot(r4,11,Wifi2G,9,0,114,1,77);slot(r4,13,Wifi5G,9,0,131,0);
  w.observe(r4,t+40,t+40);c.sync(r4,w,t+40);
  assert(c.count()==1&&c.parked()==3&&c.held()==0&&c.consistent());
  // clear() (stop) parks everything; reaping returns every allocation.
  c.clear();assert(!c.count()&&c.consistent());reapAll(c);assert(liveAllocs==0&&!c.parked());
  // Worst case bound: Slots published + staging + aborted staging fit in Graves.
  HostReply f=reply(q,RFIntel,true,9);slot(f,11,Wifi2G,9,0,211,1);slot(f,12,Wifi5G,9,0,221,1);slot(f,13,Wifi5G,9,0,231,1);
  w.observe(f,t+50,t+50);c.sync(f,w,t+50);
  for(unsigned i=0;i<3;++i)assert(pull(c,f,i,w,t+50,i?w5:w2)==GridIngest::Committed);
  HostReply f2=reply(q,RFIntel,true,9);slot(f2,11,Wifi2G,9,0,212,1);slot(f2,12,Wifi5G,9,0,222,1);slot(f2,13,Wifi5G,9,0,232,1);
  w.observe(f2,t+60,t+60);c.sync(f2,w,t+60);
  assert(start(c,f2,0,w,t+60));                     // staging 1
  uint8_t* b2=(uint8_t*)malloc(GridV2::RECORD_BYTES);++liveAllocs;
  assert(c.begin(f2,1,w,t+60,b2));                  // aborts staging 1 (parked), staging 2 (no reap between: allowed only because nothing was parked)
  c.clear();assert(c.parked()<=GridIngest::Cache<3>::Graves&&c.consistent()&&!c.counters().leaked);
  reapAll(c);assert(liveAllocs==0);
  // The destructor frees whatever is still held.
  assert(start(c,f2,0,w,t+60));--liveAllocs;
 }
 assert(liveAllocs==0);
 printf("memory: buffers sized per survey, parked/reaped outside the lock, no leaks\n");
}

int main(){
 records();endToEnd();edges();memory();
 puts("grid_ingest: PASS");
}
