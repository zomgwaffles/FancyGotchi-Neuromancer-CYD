// P5.2D host fixture: CYD profile selection, poll timing and observation
// windows, end to end over the P5.2B bridge and P5.2C survey store.
// g++ -std=c++11 -Wall -Wextra -Werror tools/grid_profile_test.cpp -o grid_profile_test
#include "../include/grid_profile.h"
#include "../include/grid_survey_store.h"
#include <cassert>
#include <cstdio>
using namespace GridProfile;
using GridScheduler::Idle;using GridScheduler::GridRun;using GridScheduler::RFIntel;using GridScheduler::NetIntel;using GridScheduler::GhostSignal;
using GridScheduler::Wifi2G;using GridScheduler::Wifi5G;using GridScheduler::Ble;using GridScheduler::roleBit;
using GridV2::HostReply;using GridV2::HostRequest;using GridV2::WorkerSlot;
static const uint64_t BRIDGE=0xB0,SESSION=0x5E55,CYD=0xC0;

// Copy of main.cpp windowPage(): subpages collapse to their launcher window.
static uint8_t windowPage(uint8_t p){switch(p){case 13:case 8:return 9;default:return p;}}
// RF INTEL has no CYD page since 2026-12-04; the model still supports the program.
static Inputs rfProgram(){Inputs in;in.program=ProgRfIntel;return in;}
static Inputs tool(uint8_t page,bool run=false,bool ble=true){Inputs in;in.runActive=run;in.gridBle=ble;in.program=programForWindow(windowPage(page));return in;}
static Selection sel(Profile p,bool ble=true){Selection s;s.profile=p;s.gridBle=ble;return s;}

static void selection(){
 // Every tool page the CYD defines (0..17).
 for(uint8_t p=0;p<18;++p){
  const Profile want=(p==9||p==8||p==13)?NetIntel:p==16?GhostSignal:Idle;   // retired 3/5/11, 15/4: idle
  assert(select(tool(p))==sel(want));
  assert(select(tool(p,true))==sel(GridRun));                    // active run takes precedence
 }
 assert(select(tool(0,true,false))==sel(GridRun,false));
 assert(select(tool(9,false,false))==sel(NetIntel));               // gridBle normalized outside GRID RUN
 assert(requiredRoles(sel(Idle))==7&&requiredRoles(sel(GridRun))==7&&requiredRoles(sel(GridRun,false))==3);
 assert(requiredRoles(sel(RFIntel))==3&&requiredRoles(sel(NetIntel))==3&&requiredRoles(sel(GhostSignal))==4);
 // Controller: subpage navigation inside a program never opens a new window.
 Controller c;c.begin(tool(2),100);assert(c.selection()==sel(Idle));
 assert(c.update(rfProgram(),200));                                    // open RF INTEL
 assert(!c.update(rfProgram(),300)&&!c.update(rfProgram(),400)&&!c.update(rfProgram(),500));
 assert(c.update(tool(15),600)&&c.selection()==sel(Idle));          // retired BLACK ICE page: idle
 assert(!c.update(tool(4),700)&&!c.update(tool(2),800)&&!c.update(tool(10),900)); // retired ICE WATCH, launcher, DATA VAULT: all idle
 assert(c.update(tool(16),1000)&&c.selection()==sel(GhostSignal));
 HostRequest q;c.request(q);assert(q.profile==GhostSignal&&q.flags==GridV2::HostGridBle);
 assert(c.update(tool(0,true,false),1100));c.request(q);assert(q.profile==GridRun&&q.flags==0);
 assert(GridV2::hostRequestValid([&]{HostRequest h=q;h.bridge=BRIDGE;h.controller=CYD;h.session=SESSION;h.challenge=1;h.nonce=2;return h;}(),BRIDGE,SESSION,1));
}

static void poller(){
 for(uint32_t base:{1000u,0xFFFFF000u}){                            // also across millis() wrap
  Poller p;p.begin(base);assert(p.ready(base));
  p.sent(base,1500);assert(!p.ready(base+11499)&&p.ready(base+11500));
  p.changed(base+3000);assert(p.next==base+3500);                  // change -> poll 500 ms later
  p.changed(base+3200);assert(p.next==base+3500);                  // rapid navigation does not postpone
  p.sent(base+3500,0);p.changed(base+3600);assert(p.next==base+5500); // never closer than 2 s
  p.sent(base+5500,9999);assert(p.next==base+5500+12000);           // jitter clamped to 2 s
  p.changed(base+5500+11900);assert(p.next==base+5500+12000);       // regular poll already sooner
 }
}

// ---- end to end over GridLease::Bridge + GridSurvey store ----
static GridSurvey::BridgeStore store;
struct Sim {
 GridLease::Bridge bridge;GridLease::Node n[3];const uint64_t ids[3]={11,12,13};
 Controller ctl;uint64_t challenge=0x100;uint64_t surveyId=0x1000;
 void renewAll(uint32_t t){
  for(unsigned i=0;i<3;++i){
   n[i].expire(t);
   const GridLease::Reply m=bridge.worker(ids[i],GridScheduler::All,n[i].role,n[i].generation,n[i].epoch,t);
   GridV2::JobReply r;r.status=m.status;r.role=m.role;r.profile=m.profile;r.generation=m.generation;r.epoch=m.epoch;r.leaseMs=m.leaseMs;
   n[i].apply(r,t);
  }
  store.sync(bridge,t);
 }
 // One CYD poll: request written at sentAt, bridge processes it latency ms later.
 HostReply poll(uint32_t sentAt,uint32_t latency=0){
  const uint32_t at=sentAt+latency;
  HostRequest q;q.bridge=BRIDGE;q.controller=CYD;q.session=SESSION;q.challenge=++challenge;q.nonce=challenge*3;ctl.request(q);
  assert(GridV2::hostRequestValid(q,BRIDGE,SESSION,challenge));
  bridge.host(CYD,Profile(q.profile),(q.flags&GridV2::HostGridBle)!=0,at);store.sync(bridge,at);
  HostReply r;r.bridge=q.bridge;r.controller=q.controller;r.session=q.session;r.challenge=q.challenge;r.nonce=q.nonce;
  bridge.fill(r);store.fill(r,at);assert(GridV2::hostReplyValid(r,q));
  ctl.window.observe(r,sentAt,at+latency);ctl.poller.sent(at+latency,0);
  return r;
 }
 int idx(Role role) const {for(unsigned i=0;i<3;++i)if(n[i].role==role)return int(i);return -1;}
 // A worker's survey, scanned in its current epoch, fully received at t.
 uint64_t upload(unsigned i,uint16_t total,uint32_t t,uint8_t truncated=0){
  const uint64_t id=++surveyId;
  for(uint16_t off=0;;){
   GridV2::SurveyUpload p;p.role=n[i].role;p.node=ids[i];p.session=SESSION;p.jobNonce=7;p.survey=id;p.nonce=id+off;
   p.generation=n[i].generation;p.epoch=n[i].epoch;p.scanMs=1200;p.total=total;p.offset=off;p.truncated=truncated;p.filtered=0;
   const unsigned rem=total-off;p.count=uint8_t(rem<3?rem:3);
   assert(GridV2::uploadValid(p)&&bridge.uploadAllowed(p.node,p.role,p.generation,t));
   const auto a=store.upload(p,t);assert(a.result==GridSurvey::Accepted||a.result==GridSurvey::Published);
   if(a.complete)return id;
   off=a.next;
  }
 }
};

static void endToEnd(){
 Sim s;uint32_t t=50000;s.bridge.begin(t);store.clear();
 s.ctl.begin(tool(2),t);                                            // SENSE/NET launcher: idle
 assert(s.ctl.window.state(t)==Offline);
 s.renewAll(t+100);
 assert(s.poll(t+200).guard&&s.ctl.window.state(t+200)==Switching); // boot guard
 t+=GridLease::GUARD_MS;s.renewAll(t);s.poll(t);s.renewAll(t+100);s.poll(t+200);
 assert(s.ctl.window.state(t+200)==Acquiring&&s.ctl.window.bridgeSettled());
 // Idle 1/1/1: a 2.4 GHz survey before RF INTEL opens.
 const int w2=s.idx(Wifi2G);s.upload(unsigned(w2),5,t+300);
 assert(s.poll(t+400).workers[w2].flags&GridV2::SlotComplete);
 assert(s.ctl.window.state(t+400)==Partial);                        // idle window: 2G only
 // Open RF INTEL. Until the bridge switches: Switching; no premature poll.
 t+=1000;assert(s.ctl.update(rfProgram(),t));
 assert(s.ctl.window.state(t)==Switching&&!s.ctl.poller.ready(t+1399)&&s.ctl.poller.ready(t+1400)); // last poll 600 ms ago: 2 s gap wins
 HostReply r=s.poll(t+1400);
 assert(r.effectiveProfile==RFIntel&&s.ctl.window.isBound()&&s.ctl.window.boundEpoch()==r.epoch);
 assert(r.workers[w2].flags&GridV2::SlotComplete);                  // bridge still serves the old survey...
 assert(!s.ctl.window.accepts(r.workers[w2],r.session,t+1400));     // ...but it predates the window and epoch
 assert(s.ctl.window.state(t+1400)==Acquiring);
 // Workers pick up the RF INTEL plan (1/2/0) and acknowledge.
 s.renewAll(t+1500);s.renewAll(t+1550);r=s.poll(t+1600);   // second renewal echoes the assignment (ack)
 assert(s.ctl.window.bridgeSettled()&&!s.ctl.window.unmetMask());
 assert(s.idx(Ble)<0&&s.idx(Wifi2G)>=0&&s.idx(Wifi5G)>=0);
 s.upload(unsigned(s.idx(Wifi2G)),8,t+3000);s.poll(t+3100);
 assert(s.ctl.window.state(t+3100)==Partial&&s.ctl.window.freshRoles(t+3100)==roleBit(Wifi2G));
 s.upload(unsigned(s.idx(Wifi5G)),4,t+4000);s.poll(t+4100);
 assert(s.ctl.window.state(t+4100)==Live);
 // Subpage navigation (RF INTEL -> RECON -> SPECTRUM) keeps the same window and epoch.
 const uint32_t e=s.ctl.window.boundEpoch();
 assert(!s.ctl.update(rfProgram(),t+4200)&&!s.ctl.update(rfProgram(),t+4300));
 s.poll(t+5000);assert(s.ctl.window.state(t+5000)==Live&&s.ctl.window.boundEpoch()==e);
 // No new surveys: Live until the newest is older than FRESH_MS, then Stale.
 const uint32_t last2=t+3000,last5=t+4000;
 for(uint32_t at=t+6000;at<=t+31000;at+=5000){s.renewAll(at);s.poll(at+10);}  // last poll t+31010
 assert(s.ctl.window.state(last2+FRESH_MS)==Live);                  // exactly FRESH_MS old: still fresh
 assert(s.ctl.window.state(last2+FRESH_MS+1)==Partial);             // 2G aged out first
 assert(s.ctl.window.state(last5+FRESH_MS)==Partial&&s.ctl.window.state(last5+FRESH_MS+1)==Stale);
 // Close and reopen RF INTEL between polls: same bridge epoch, fresh window.
 t+=40000;s.renewAll(t);s.poll(t);
 assert(s.ctl.update(tool(2),t+100)&&s.ctl.update(rfProgram(),t+200)); // bridge never saw IDLE
 const uint64_t before5=s.upload(unsigned(s.idx(Wifi5G)),3,t+150);  // received just before reopen
 r=s.poll(t+800);assert(s.ctl.window.boundEpoch()==e);
 const WorkerSlot* old=nullptr;for(unsigned i=0;i<r.workerCount;++i)if(r.workers[i].survey==before5)old=&r.workers[i];
 assert(old&&!s.ctl.window.accepts(*old,r.session,t+800)&&s.ctl.window.state(t+800)==Acquiring);
 s.upload(unsigned(s.idx(Wifi5G)),3,t+900);s.upload(unsigned(s.idx(Wifi2G)),3,t+950);s.poll(t+1000);
 assert(s.ctl.window.state(t+1000)==Live);
 // CYD stops polling > 45 s: bridge falls back to IDLE; when polling resumes
 // the window rebinds to the new epoch and starts acquiring again.
 t+=1000;for(uint32_t at=t+5000;at<t+50000;at+=5000)s.renewAll(at);
 t+=50000;s.renewAll(t);
 assert(s.bridge.effective()==Idle);
 assert(s.ctl.window.state(t)==Offline);                            // no reply for > LINK_MS
 r=s.poll(t+10);assert(r.effectiveProfile==RFIntel&&s.ctl.window.boundEpoch()!=e);
 assert(s.ctl.window.state(t+10)==Acquiring);
 // Close the tool: idle window, Switching until the bridge follows.
 assert(s.ctl.update(tool(2),t+20)&&s.ctl.window.state(t+20)==Switching);
 s.poll(t+600);assert(s.ctl.window.state(t+600)!=Switching&&s.ctl.window.selection()==sel(Idle));
}

// ---- synthetic replies for edge cases ----
static HostRequest req(Profile p,bool ble=true){
 HostRequest q;q.bridge=BRIDGE;q.controller=CYD;q.session=SESSION;q.challenge=5;q.nonce=6;q.profile=p;q.flags=ble?GridV2::HostGridBle:0;return q;
}
static HostReply reply(const HostRequest& q,Profile effective,bool ble,uint32_t epoch,uint64_t session=SESSION){
 HostReply r;r.bridge=q.bridge;r.controller=q.controller;r.session=session;r.challenge=q.challenge;r.nonce=q.nonce;
 r.desiredProfile=q.profile;r.effectiveProfile=effective;r.epoch=epoch;r.flags=(ble?GridV2::HostGridBle:0)|GridV2::HostSettled;return r;
}
static void slot(HostReply& r,uint64_t worker,Role role,uint32_t epoch,uint32_t ageMs,bool complete=true,bool truncated=false){
 WorkerSlot& w=r.workers[r.workerCount++];w.worker=worker;w.generation=uint32_t(worker);w.role=role;w.capabilities=GridScheduler::All;w.flags=GridV2::SlotAcked;
 if(complete){w.survey=worker*100+epoch;w.surveyEpoch=epoch;w.ageMs=ageMs;w.records=3;w.flags|=GridV2::SlotComplete|(truncated?GridV2::SlotTruncated:0);}
}
static void edges(){
 for(uint32_t t0:{100000u,0xFFFFFFFFu-20000u}){                     // also across millis() wrap
  Window w;const uint32_t t=t0;
  // GRID RUN with BLE off: a bridge still on BLE-on GRID RUN is not effective yet.
  w.open(sel(GridRun,false),t);
  HostRequest q=req(GridRun,false);HostReply r=reply(q,GridRun,true,4);
  assert(GridV2::hostReplyValid(r,q));w.observe(r,t+100,t+150);assert(w.state(t+150)==Switching&&!w.isBound());
  r=reply(q,GridRun,false,5);slot(r,11,Wifi2G,5,0);slot(r,12,Wifi5G,5,0);
  assert(GridV2::hostReplyValid(r,q));
  w.observe(r,t+1000,t+1050);assert(w.state(t+1050)==Live);
  // Receipt bound is conservative: request written 60 ms before the bridge
  // computed age 0 -> receipt bound is the write time, which must be >= open.
  Window x;x.open(sel(RFIntel),t+2000);HostRequest qx=req(RFIntel);
  HostReply rx=reply(qx,RFIntel,true,9);slot(rx,11,Wifi2G,9,40);slot(rx,12,Wifi5G,9,0);
  x.observe(rx,t+2030,t+2100);                                        // 2G bound t+1990 < open: rejected
  assert(x.freshRoles(t+2100)==roleBit(Wifi5G)&&x.state(t+2100)==Partial);
  // RF INTEL 1/2/0: two 5 GHz collectors; the role stays fresh on the newer
  // survey even though the slot sorted last (worker 13) is older.
  Window two;two.open(sel(RFIntel),t+3000);
  HostReply r2=reply(qx,RFIntel,true,9);slot(r2,11,Wifi2G,9,0);slot(r2,12,Wifi5G,9,0);slot(r2,13,Wifi5G,9,20000);
  assert(GridV2::hostReplyValid(r2,qx));two.observe(r2,t+25000,t+25050);
  assert(two.state(t+25000+FRESH_MS)==Live&&two.state(t+25000+FRESH_MS+1)==Stale);
  // Unmet required role keeps the window Partial even with every staffed role fresh.
  Window u;u.open(sel(GridRun),t);HostRequest qu=req(GridRun);
  HostReply ru=reply(qu,GridRun,true,7);slot(ru,11,Wifi2G,7,0);slot(ru,12,Wifi5G,7,0);ru.unmetMask=roleBit(Ble);
  assert(GridV2::hostReplyValid(ru,qu));u.observe(ru,t+10,t+20);
  assert(u.unmetMask()==roleBit(Ble)&&u.state(t+20)==Partial);
  // Truncated survey keeps the window Partial.
  Window tr;tr.open(sel(GhostSignal),t);HostRequest qt=req(GhostSignal);
  HostReply rt=reply(qt,GhostSignal,true,3);slot(rt,11,Ble,3,0,true,true);slot(rt,12,Ble,3,0);
  tr.observe(rt,t+10,t+20);assert(tr.state(t+20)==Partial);
  // Wrong epoch, incomplete slot, role the profile does not need: ignored.
  Window g;g.open(sel(GhostSignal),t);HostReply rg=reply(qt,GhostSignal,true,3);
  slot(rg,11,Ble,2,0);slot(rg,12,Ble,3,0,false);slot(rg,13,Wifi2G,3,0);
  assert(GridV2::hostReplyValid(rg,qt));g.observe(rg,t+10,t+20);assert(g.state(t+20)==Acquiring);
  // Bridge reboot (new session, same epoch number): rebinds, starts over.
  HostReply rs=reply(qt,GhostSignal,true,3);slot(rs,11,Ble,3,0);tr.observe(rs,t+30,t+40);assert(tr.state(t+40)==Live);
  HostReply rb=reply(qt,GhostSignal,true,3,SESSION+1);tr.observe(rb,t+50,t+60);
  assert(tr.state(t+60)==Acquiring&&!tr.accepts(rs.workers[0],SESSION,t+30));
  // Guard reply: Switching. Link lost: Offline after LINK_MS; open() keeps link state.
  HostReply rgd=reply(qt,Idle,true,1);rgd.guard=1;rgd.flags=GridV2::HostGridBle;
  assert(GridV2::hostReplyValid(rgd,qt));tr.observe(rgd,t+70,t+80);assert(tr.state(t+80)==Switching);
  assert(tr.state(t+80+LINK_MS)==Switching&&tr.state(t+80+LINK_MS+1)==Offline);
  tr.open(sel(Idle),t+90);assert(tr.state(t+90)==Switching);
 }
}

int main(){
 selection();poller();endToEnd();edges();
 puts("grid_profile: PASS");
}
