// P5.2C host fixture: per-worker survey storage over the P5.2B lease model.
// g++ -std=c++11 -Wall -Wextra -Werror tools/grid_survey_test.cpp -o grid_survey_test
#include "../include/grid_survey_store.h"
#include <cassert>
#include <cstdio>
#include <cstring>
using namespace GridLease;
using namespace GridSurvey;
using GridV2::SurveyUpload;using GridV2::SurveyAck;using GridV2::HostReply;using GridV2::HostRequest;
using GridV2::RecordRequest;using GridV2::RecordReply;using GridV2::WorkerSlot;
static const uint64_t BRIDGE=0xB0,SESSION=0x5E55,CYD=0xC0;

// Deterministic record bytes so read-back proves which worker/survey they came from.
static uint8_t pattern(uint64_t worker,uint64_t survey,unsigned record,unsigned byte){
 return uint8_t(worker*31u+survey*7u+record*13u+byte+1u);
}
struct Survey {uint64_t node=0,id=0;uint8_t role=0,truncated=0;uint16_t total=0,next=0,filtered=0;uint32_t generation=0,epoch=0,scanMs=1500;};

struct Sim {
 Bridge bridge;uint64_t challenge=0x100;HostRequest lastHost;
 Reply renew(uint64_t id,Node& node,uint32_t now){
  node.expire(now);
  const Reply m=bridge.worker(id,All,node.role,node.generation,node.epoch,now);
  GridV2::JobReply r;r.status=m.status;r.role=m.role;r.profile=m.profile;r.generation=m.generation;r.epoch=m.epoch;r.leaseMs=m.leaseMs;
  node.apply(r,now);
  return m;
 }
 HostReply hostPoll(Profile p,bool ble,uint32_t now,const void* store=nullptr,
                    void(*attach)(const void*,HostReply&,uint32_t)=nullptr){
  HostRequest q;q.bridge=BRIDGE;q.controller=CYD;q.session=SESSION;q.challenge=++challenge;q.nonce=challenge*3;
  q.profile=p;q.flags=ble?GridV2::HostGridBle:0;
  assert(GridV2::hostRequestValid(q,BRIDGE,SESSION,challenge));
  bridge.host(CYD,p,ble,now);
  HostReply r;r.bridge=q.bridge;r.controller=q.controller;r.session=q.session;r.challenge=q.challenge;r.nonce=q.nonce;
  bridge.fill(r);
  if(attach)attach(store,r,now);
  assert(GridV2::hostReplyValid(r,q));
  lastHost=q;return r;
 }
};
template<class S> static void attachFn(const void* s,HostReply& r,uint32_t now){static_cast<const S*>(s)->fill(r,now);}

static Survey start(uint64_t node,const Node& n,uint64_t id,uint16_t total){
 Survey s;s.node=node;s.id=id;s.role=n.role;s.generation=n.generation;s.epoch=n.epoch;s.total=total;
 s.filtered=n.role==Ble?2:0;return s;
}
static SurveyUpload pageFor(const Survey& s,uint16_t offset){
 SurveyUpload p;p.role=s.role;p.node=s.node;p.session=SESSION;p.jobNonce=0x77;p.survey=s.id;p.nonce=s.id^offset^0x55;
 p.generation=s.generation;p.epoch=s.epoch;p.scanMs=s.scanMs;p.total=s.total;p.offset=offset;p.filtered=s.filtered;p.truncated=s.truncated;
 const unsigned remaining=s.total-offset;p.count=uint8_t(remaining<RECORD_PAGE?remaining:RECORD_PAGE);
 for(unsigned i=0;i<p.count;++i)for(unsigned b=0;b<RECORD_BYTES;++b)p.data[i][b]=pattern(s.node,s.id,offset+i,b);
 return p;
}
// Bridge side of one upload page: fence, store, ack validity.
template<class S> static Ack send(S& store,const Bridge& b,const SurveyUpload& p,uint32_t now){
 assert(GridV2::uploadValid(p));
 if(!b.uploadAllowed(p.node,p.role,p.generation,now)){Ack a;return a;}  // caller's fence: no store, no ack
 const Ack a=store.upload(p,now);
 if(a.result!=Rejected){SurveyAck k;S::ack(p,a,k);assert(GridV2::ackValid(k,p));}
 assert(store.consistent());
 return a;
}
// Node side: one connection sends at most four pages (as grid_node does).
template<class S> static Ack connection(S& store,const Bridge& b,Survey& s,uint32_t now){
 Ack a;
 for(unsigned i=0;i<4;++i){
  a=send(store,b,pageFor(s,s.next),now);
  if(a.result==Rejected)return a;
  s.next=a.next;
  if(a.complete)return a;
 }
 return a;
}
template<class S> static void uploadAll(S& store,const Bridge& b,Survey& s,uint32_t& now){
 for(unsigned guard=0;guard<100;++guard){if(connection(store,b,s,now).complete)return;now+=900;}
 assert(false);
}
static const WorkerSlot* slotOf(const HostReply& r,uint64_t worker){
 for(unsigned i=0;i<r.workerCount;++i)if(r.workers[i].worker==worker)return &r.workers[i];
 return nullptr;
}
// CYD side: read every page of a reported snapshot and check its bytes.
template<class S> static void readBack(const S& store,const Sim& sim,const HostReply& r,uint64_t worker,uint64_t survey,uint32_t now){
 const WorkerSlot* w=slotOf(r,worker);assert(w&&(w->flags&GridV2::SlotComplete)&&w->survey==survey);
 for(uint16_t off=0;;off=uint16_t(off+RECORD_PAGE)){
  RecordRequest q;q.bridge=BRIDGE;q.controller=CYD;q.session=SESSION;q.hostNonce=sim.lastHost.nonce;q.worker=worker;q.survey=survey;
  q.nonce=0x900+off;q.generation=w->generation;q.offset=off;
  assert(GridV2::recordRequestValid(q,sim.lastHost));
  RecordReply out;assert(store.page(q,sim.bridge,now,out));
  assert(GridV2::recordReplyValid(out,q,*w));
  for(unsigned i=0;i<out.count;++i)for(unsigned b=0;b<RECORD_BYTES;++b)assert(out.data[i][b]==pattern(worker,survey,off+i,b));
  if(off+out.count>=out.total)break;
 }
}
template<class S> static bool pageRefused(const S& store,const Sim& sim,uint64_t worker,uint64_t survey,uint32_t generation,uint32_t now){
 RecordRequest q;q.bridge=BRIDGE;q.controller=CYD;q.session=SESSION;q.hostNonce=sim.lastHost.nonce;q.worker=worker;q.survey=survey;q.nonce=1;q.generation=generation;
 RecordReply out;return !store.page(q,sim.bridge,now,out);
}
// Boot -> guard -> GRID RUN 1/1/1 with three collectors.
static uint32_t boot(Sim& s,Node& a,Node& b,Node& c,uint32_t t0){
 s.bridge.begin(t0);
 s.renew(11,a,t0+100);s.renew(12,b,t0+200);s.renew(13,c,t0+300);
 const uint32_t t=t0+GUARD_MS;
 s.bridge.host(CYD,GridRun,true,t);
 s.renew(11,a,t);s.renew(12,b,t);s.renew(13,c,t);
 assert(a.role==Wifi2G||a.role==Wifi5G||a.role==Ble);
 assert(a.role!=b.role&&b.role!=c.role&&a.role!=c.role&&a.role&&b.role&&c.role);
 return t;
}

typedef Store<3,6> Actual;          // three collectors, 2 buffers each: never evicts
static Actual actual;
static BridgeStore recommended;     // firmware recommendation
static Store<3,4> tight;            // constrained pool: eviction path
static Store<2,3> small;            // fewer slots than workers: Full path

static void sizes(){
 printf("survey buffer %u B | Store<3,6> %u B | BridgeStore<6,9> %u B | Store<6,12> %u B | v1 surveys[3] ~%u B\n",
  BUFFER_BYTES,(unsigned)sizeof(Store<3,6>),(unsigned)sizeof(BridgeStore),(unsigned)sizeof(Store<6,12>),3u*(BUFFER_BYTES+40u));
 assert(BUFFER_BYTES==6656);
 assert(sizeof(Store<3,6>)<6*BUFFER_BYTES+512);
 assert(sizeof(BridgeStore)<9*BUFFER_BYTES+1024);
}

// Full 128-record surveys from all three workers, interleaved four pages per
// connection; then empty surveys; done stays readable during the next upload.
static void interleaved(){
 Sim sim;Node a,b,c;uint32_t t=boot(sim,a,b,c,1000);actual.clear();actual.stats=Stats{};
 Survey sa=start(11,a,0xA1,RECORD_CAP),sb=start(12,b,0xB1,RECORD_CAP),sc=start(13,c,0xC1,RECORD_CAP);
 sa.truncated=1;
 unsigned rounds=0;
 while(!(sa.next==sa.total&&sb.next==sb.total&&sc.next==sc.total)){
  t+=1000;sim.renew(11,a,t);sim.renew(12,b,t);sim.renew(13,c,t);
  for(Survey* s:{&sa,&sb,&sc})if(s->next<s->total)connection(actual,sim.bridge,*s,t);
  // Before completion nothing is reported for a worker.
  if(sa.next<sa.total){HostReply r=sim.hostPoll(GridRun,true,t,&actual,attachFn<Actual>);assert(!(slotOf(r,11)->flags&GridV2::SlotComplete));}
  assert(++rounds<40);
 }
 assert(rounds==11);                                           // 43 pages / 4 per connection
 assert(actual.stats.published==3&&!actual.stats.evicted&&!actual.stats.restarts&&!actual.stats.rejected&&actual.buffersInUse()==3);
 HostReply r=sim.hostPoll(GridRun,true,t,&actual,attachFn<Actual>);
 for(uint64_t w:{11ull,12ull,13ull}){const WorkerSlot* s=slotOf(r,w);assert(s->records==RECORD_CAP&&s->surveyEpoch==sim.bridge.epoch());}
 assert(slotOf(r,11)->flags&GridV2::SlotTruncated);
 assert(!(slotOf(r,12)->flags&GridV2::SlotTruncated));
 readBack(actual,sim,r,11,0xA1,t);readBack(actual,sim,r,12,0xB1,t);readBack(actual,sim,r,13,0xC1,t);
 // Next survey from worker 12 stages while 0xB1 stays readable.
 Survey sb2=start(12,b,0xB2,20);
 t+=500;assert(connection(actual,sim.bridge,sb2,t).result==Accepted&&sb2.next==12);
 r=sim.hostPoll(GridRun,true,t,&actual,attachFn<Actual>);assert(slotOf(r,12)->survey==0xB1);
 readBack(actual,sim,r,12,0xB1,t);
 assert(actual.buffersInUse()==4);
 t+=500;assert(connection(actual,sim.bridge,sb2,t).result==Published);
 r=sim.hostPoll(GridRun,true,t,&actual,attachFn<Actual>);
 assert(slotOf(r,12)->survey==0xB2&&slotOf(r,12)->records==20&&slotOf(r,12)->ageMs==0);
 readBack(actual,sim,r,12,0xB2,t);
 assert(pageRefused(actual,sim,12,0xB1,b.generation,t));     // superseded survey
 assert(actual.buffersInUse()==3);                            // old done buffer returned
 // Empty fresh survey is valid and complete, distinct from "no survey".
 Survey e=start(13,c,0xC2,0);t+=500;
 assert(send(actual,sim.bridge,pageFor(e,0),t).result==Published);
 r=sim.hostPoll(GridRun,true,t,&actual,attachFn<Actual>);
 assert((slotOf(r,13)->flags&GridV2::SlotComplete)&&slotOf(r,13)->records==0&&slotOf(r,13)->survey==0xC2);
 readBack(actual,sim,r,13,0xC2,t);
}

// Page-level protocol: duplicate, gap, restart, header change, re-upload.
static void pages(){
 Sim sim;Node a,b,c;uint32_t t=boot(sim,a,b,c,5000);actual.clear();actual.stats=Stats{};
 Survey s=start(11,a,0xD1,9);
 assert(send(actual,sim.bridge,pageFor(s,0),t).next==3);
 Ack k=send(actual,sim.bridge,pageFor(s,0),t);assert(k.result==Accepted&&k.next==3);   // duplicate page
 k=send(actual,sim.bridge,pageFor(s,6),t);assert(k.result==Accepted&&k.next==3);      // gap: resend from 3
 SurveyUpload bad=pageFor(s,3);bad.total=12;bad.count=3;
 assert(send(actual,sim.bridge,bad,t).result==Rejected);                               // header changed mid-survey
 bad=pageFor(s,3);bad.truncated=1;assert(send(actual,sim.bridge,bad,t).result==Rejected);
 bad=pageFor(s,3);bad.epoch^=1;assert(send(actual,sim.bridge,bad,t).result==Rejected);
 assert(actual.stats.rejected==3);
 assert(send(actual,sim.bridge,pageFor(s,3),t).next==6);
 // Unknown survey mid-stream (bridge lost state): restart, nothing stored.
 Survey other=start(12,b,0xE1,9);
 k=send(actual,sim.bridge,pageFor(other,3),t);assert(k.result==Restart&&k.next==0&&!k.complete);
 assert(!actual.slotFor(12)&&actual.stats.restarts==1);
 // A new survey id from the same worker at offset 0 replaces its partial staging.
 Survey s2=start(11,a,0xD2,4);
 assert(send(actual,sim.bridge,pageFor(s2,0),t).next==3);
 assert(send(actual,sim.bridge,pageFor(s,6),t).result==Restart);                        // old partial gone
 assert(send(actual,sim.bridge,pageFor(s2,3),t).result==Published);
 // Re-sent final page after publish: Duplicate, age not reset.
 t+=2000;k=send(actual,sim.bridge,pageFor(s2,3),t);assert(k.result==Duplicate&&k.complete&&k.next==4);
 HostReply r=sim.hostPoll(GridRun,true,t,&actual,attachFn<Actual>);assert(slotOf(r,11)->ageMs==2000);
 // Out-of-bounds page rejected by the store itself (backstop).
 SurveyUpload oob=pageFor(s2,0);oob.offset=3;oob.count=3;assert(actual.upload(oob,t).result==Rejected);
 assert(actual.consistent());
}

// Reassignment during upload, two collectors on one role, worker loss.
static void reassignment(){
 Sim sim;Node a,b,c;uint32_t t=boot(sim,a,b,c,9000);actual.clear();actual.stats=Stats{};
 Node* ns[3]={&a,&b,&c};const uint64_t ids[3]={11,12,13};
 unsigned bi=0;while(ns[bi]->role!=Ble)++bi;
 Node* wifi2=nullptr;uint64_t w2=0;for(unsigned i=0;i<3;++i)if(ns[i]->role==Wifi2G){wifi2=ns[i];w2=ids[i];}
 Node* wifi5=nullptr;uint64_t w5=0;for(unsigned i=0;i<3;++i)if(ns[i]->role==Wifi5G){wifi5=ns[i];w5=ids[i];}
 Node& ble=*ns[bi];const uint64_t bid=ids[bi];
 // BLE worker: one complete survey plus a partial one.
 Survey done=start(bid,ble,0xF1,6);uploadAll(actual,sim.bridge,done,t);
 Survey part=start(bid,ble,0xF2,30);connection(actual,sim.bridge,part,t);assert(part.next==12);
 Survey s5=start(w5,*wifi5,0x51,7);uploadAll(actual,sim.bridge,s5,t);
 const uint32_t oldGen=ble.generation;
 // RF INTEL: BLE worker moves to 5 GHz with a new generation.
 t+=100;sim.bridge.host(CYD,RFIntel,true,t);
 for(unsigned i=0;i<3;++i)sim.renew(ids[i],*ns[i],t);
 assert(ble.role==Wifi5G&&ble.generation!=oldGen&&wifi5->role==Wifi5G&&wifi2->role==Wifi2G);
 // Before sync the generation check alone already hides the old snapshot.
 HostReply r=sim.hostPoll(RFIntel,true,t,&actual,attachFn<Actual>);
 assert(!(slotOf(r,bid)->flags&GridV2::SlotComplete));
 assert(pageRefused(actual,sim,bid,0xF1,oldGen,t));
 assert(pageRefused(actual,sim,bid,0xF1,ble.generation,t));
 actual.sync(sim.bridge,t);
 assert(!actual.slotFor(bid)&&actual.stats.dropped==2);      // done + staging released
 // Old-generation pages are fenced by the bridge before the store sees them.
 assert(!sim.bridge.uploadAllowed(bid,Ble,oldGen,t));
 assert(send(actual,sim.bridge,pageFor(part,12),t).result==Rejected&&!actual.slotFor(bid));
 // The unchanged 5 GHz worker keeps its snapshot (generation unchanged).
 assert(slotOf(r,w5)->survey==0x51);
 // Two collectors on 5 GHz: separate snapshots, no overwrite.
 Survey x=start(bid,ble,0x52,8),y=start(w5,*wifi5,0x53,5);
 for(unsigned round=0;round<4;++round){t+=900;connection(actual,sim.bridge,x,t);connection(actual,sim.bridge,y,t);}
 assert(x.next==8&&y.next==5);
 r=sim.hostPoll(RFIntel,true,t,&actual,attachFn<Actual>);
 assert(slotOf(r,bid)->role==Wifi5G&&slotOf(r,w5)->role==Wifi5G);
 readBack(actual,sim,r,bid,0x52,t);readBack(actual,sim,r,w5,0x53,t);
 // Epoch-only change (RF INTEL -> NET INTEL, same plan): snapshots kept, older epoch label.
 const uint32_t e=sim.bridge.epoch();t+=100;sim.bridge.host(CYD,NetIntel,true,t);
 for(unsigned i=0;i<3;++i)sim.renew(ids[i],*ns[i],t);
 actual.sync(sim.bridge,t);assert(sim.bridge.epoch()!=e);
 r=sim.hostPoll(NetIntel,true,t,&actual,attachFn<Actual>);
 assert(slotOf(r,w5)->survey==0x53&&slotOf(r,w5)->surveyEpoch==e);
 // Worker loss: the 2.4 GHz worker stops renewing; its data goes with it.
 Survey s2=start(w2,*wifi2,0x21,3);uploadAll(actual,sim.bridge,s2,t);
 const uint32_t lost=t+LEASE_MS+1;
 for(unsigned i=0;i<3;++i)if(ids[i]!=w2)sim.renew(ids[i],*ns[i],t+LEASE_MS-100);
 for(unsigned i=0;i<3;++i)if(ids[i]!=w2)sim.renew(ids[i],*ns[i],lost);
 actual.sync(sim.bridge,lost);
 assert(sim.bridge.count()==2&&!actual.slotFor(w2));
 r=sim.hostPoll(NetIntel,true,lost,&actual,attachFn<Actual>);
 assert(r.workerCount==2&&!slotOf(r,w2));
 assert(actual.consistent());
}

// Lease lapse and re-registration with the SAME role but a new generation
// (expiry and rejoin inside one job request, no sync in between). The old
// generation's done and staging must be fenced even though the role matches.
static void sameRoleRejoin(){
 Sim sim;Node a,b,c;uint32_t t=boot(sim,a,b,c,40000);actual.clear();actual.stats=Stats{};
 Survey done=start(11,a,0x71,5);uploadAll(actual,sim.bridge,done,t);
 Survey part=start(11,a,0x72,30);connection(actual,sim.bridge,part,t);assert(part.next==12);
 const Role role=a.role;const uint32_t oldGen=a.generation;
 HostReply r=sim.hostPoll(GridRun,true,t,&actual,attachFn<Actual>);assert(slotOf(r,11)->survey==0x71);
 // 12 and 13 keep renewing; 11 goes silent past its lease, then returns.
 sim.renew(12,b,t+LEASE_MS-100);sim.renew(13,c,t+LEASE_MS-100);
 t+=LEASE_MS+1;sim.renew(11,a,t);sim.renew(12,b,t);sim.renew(13,c,t); // 11 expires and rejoins in its own request
 assert(a.role==role&&a.generation!=oldGen);                 // same job, new fence
 // No sync yet: host view, record pages and staging must all reject the old generation.
 r=sim.hostPoll(GridRun,true,t,&actual,attachFn<Actual>);
 assert(slotOf(r,11)->generation==a.generation&&!(slotOf(r,11)->flags&GridV2::SlotComplete));
 assert(pageRefused(actual,sim,11,0x71,oldGen,t));
 assert(pageRefused(actual,sim,11,0x71,a.generation,t));
 Survey resumed=part;resumed.generation=a.generation;resumed.epoch=a.epoch;
 assert(send(actual,sim.bridge,pageFor(resumed,12),t).result==Restart);           // not appended to old staging
 actual.sync(sim.bridge,t);
 assert(!actual.slotFor(11)&&actual.stats.dropped==2);
 // Fresh survey under the new generation works normally.
 Survey fresh2=start(11,a,0x73,4);uploadAll(actual,sim.bridge,fresh2,t);
 r=sim.hostPoll(GridRun,true,t,&actual,attachFn<Actual>);readBack(actual,sim,r,11,0x73,t);
 assert(actual.consistent());
}

// Advance time while all three keep renewing (generations must not change).
static void keepAlive(Sim& sim,Node& a,Node& b,Node& c,uint32_t& t,uint32_t ms){
 const uint32_t ga=a.generation,gb=b.generation,gc=c.generation;
 while(ms){const uint32_t step=ms<5000?ms:5000;t+=step;ms-=step;sim.renew(11,a,t);sim.renew(12,b,t);sim.renew(13,c,t);}
 assert(a.generation==ga&&b.generation==gb&&c.generation==gc);
}
// Retention across millis() wraparound, and bridge reboot.
static void retention(){
 Sim sim;Node a,b,c;uint32_t t=boot(sim,a,b,c,0xFFFFFFFFu-GUARD_MS-5000);actual.clear();actual.stats=Stats{};
 Survey s=start(11,a,0x31,4);uploadAll(actual,sim.bridge,s,t);const uint32_t at=t;
 keepAlive(sim,a,b,c,t,RETAIN_MS);
 assert(t==at+RETAIN_MS&&t<at);                               // crossed the 32-bit wrap
 HostReply r=sim.hostPoll(GridRun,true,t,&actual,attachFn<Actual>);
 assert(slotOf(r,11)->survey==0x31&&slotOf(r,11)->ageMs==RETAIN_MS);
 keepAlive(sim,a,b,c,t,1);
 r=sim.hostPoll(GridRun,true,t,&actual,attachFn<Actual>);
 assert(!(slotOf(r,11)->flags&GridV2::SlotComplete));
 assert(pageRefused(actual,sim,11,0x31,a.generation,t));
 actual.sync(sim.bridge,t);assert(!actual.slotFor(11));
 // Stale staging (node gave up) is released too.
 Survey p=start(12,b,0x32,20);connection(actual,sim.bridge,p,t);assert(actual.slotFor(12));
 keepAlive(sim,a,b,c,t,RETAIN_MS);actual.sync(sim.bridge,t);assert(actual.slotFor(12)); // still within retention
 keepAlive(sim,a,b,c,t,1);actual.sync(sim.bridge,t);assert(!actual.slotFor(12));       // age, not generation
 // Bridge reboot: guard clears everything.
 Survey q=start(13,c,0x33,2);uploadAll(actual,sim.bridge,q,t);assert(actual.slotFor(13));
 sim.bridge.begin(t+10);actual.sync(sim.bridge,t+10);assert(!actual.buffersInUse());
}

// Constrained pool evicts staging (never done); fewer slots than workers -> Full.
static void constrained(){
 Sim sim;Node a,b,c;uint32_t t=boot(sim,a,b,c,20000);tight.clear();tight.stats=Stats{};
 Survey d=start(11,a,0x41,3);uploadAll(tight,sim.bridge,d,t);          // 1 done
 Survey p1=start(12,b,0x42,30),p2=start(13,c,0x43,30);
 t+=10;connection(tight,sim.bridge,p1,t);t+=10;connection(tight,sim.bridge,p2,t); // 2 stagings: pool of 4 has 3 used
 Survey p3=start(11,a,0x44,30);t+=10;connection(tight,sim.bridge,p3,t);          // 4th buffer
 assert(tight.buffersInUse()==4&&!tight.stats.evicted);
 // Worker 13 starts a new survey: it reuses its own staging buffer, no eviction.
 Survey p4=start(13,c,0x45,30);t+=10;connection(tight,sim.bridge,p4,t);assert(!tight.stats.evicted);
 // Worker 12 publishes; its done takes a buffer, its staging buffer is reused.
 uploadAll(tight,sim.bridge,p1,t);assert(tight.buffersInUse()==4);
 // Worker 12 starts another: pool full, evicts the least recently active other staging (worker 11's 0x44).
 Survey p5=start(12,b,0x46,30);t+=10;connection(tight,sim.bridge,p5,t);
 assert(tight.stats.evicted==1&&!tight.slotFor(11)->staging.held()&&tight.slotFor(11)->done.held());
 assert(send(tight,sim.bridge,pageFor(p3,p3.next),t).result==Restart);           // evicted worker restarts
 HostReply r=sim.hostPoll(GridRun,true,t,&tight,attachFn<Store<3,4>>);
 assert(slotOf(r,11)->survey==0x41);                                              // done survived
 assert(tight.consistent());
 // Store with two slots and three workers: the third worker is refused, counted.
 small.clear();small.stats=Stats{};
 Survey s1=start(11,a,0x61,1),s2=start(12,b,0x62,1),s3=start(13,c,0x63,1);
 assert(send(small,sim.bridge,pageFor(s1,0),t).result==Published);
 assert(send(small,sim.bridge,pageFor(s2,0),t).result==Published);
 assert(send(small,sim.bridge,pageFor(s3,0),t).result==Rejected&&small.stats.full==1);
 // Recommended firmware store handles all three without eviction.
 recommended.clear();
 for(Survey* s:{&s1,&s2,&s3}){s->next=0;assert(send(recommended,sim.bridge,pageFor(*s,0),t).result==Published);}
 assert(!recommended.stats.evicted&&!recommended.stats.full&&recommended.buffersInUse()==3);
}

int main(){
 sizes();interleaved();pages();reassignment();sameRoleRejoin();retention();constrained();
 puts("grid_survey: PASS");
}
