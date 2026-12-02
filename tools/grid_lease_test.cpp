// P5.2B host fixture: protocol v2 layouts/validators and lease model.
// g++ -std=c++11 -Wall -Wextra -Werror tools/grid_lease_test.cpp -o grid_lease_test
#include "../include/grid_lease.h"
#include <cassert>
#include <cstdio>
#include <cstring>
using namespace GridLease;
using GridV2::JobRequest;using GridV2::JobReply;
static const uint64_t BRIDGE=0xB0,SESSION=0x5E55,CYD=0xC0;

struct Sim {
 Bridge bridge;uint64_t challenge=0x100;
 // One authenticated job exchange; returns true when the node must drop snapshots.
 bool renew(uint64_t id,uint8_t caps,Node& node,uint32_t now,JobReply* out=nullptr){
  node.expire(now);
  JobRequest q;q.bridge=BRIDGE;q.node=id;q.session=SESSION;q.challenge=++challenge;q.nonce=challenge*7;
  q.capabilities=caps;q.claimedRole=node.role;q.claimedGeneration=node.generation;q.claimedEpoch=node.epoch;
  assert(GridV2::jobRequestValid(q,BRIDGE,SESSION,challenge));
  const Reply m=bridge.worker(id,caps,q.claimedRole,q.claimedGeneration,q.claimedEpoch,now);
  JobReply r;r.bridge=q.bridge;r.node=q.node;r.session=q.session;r.challenge=q.challenge;r.nonce=q.nonce;
  r.status=m.status;r.role=m.role;r.profile=m.profile;r.generation=m.generation;r.epoch=m.epoch;r.leaseMs=m.leaseMs;
  assert(GridV2::jobReplyValid(r,q));
  if(out)*out=r;
  return node.apply(r,now);
 }
 GridV2::HostReply hostPoll(Profile p,bool ble,uint32_t now){
  GridV2::HostRequest q;q.bridge=BRIDGE;q.controller=CYD;q.session=SESSION;q.challenge=++challenge;q.nonce=challenge*3;
  q.profile=p;q.flags=ble?GridV2::HostGridBle:0;
  assert(GridV2::hostRequestValid(q,BRIDGE,SESSION,challenge));
  bridge.host(CYD,p,ble,now);
  GridV2::HostReply r;r.bridge=q.bridge;r.controller=q.controller;r.session=q.session;r.challenge=q.challenge;r.nonce=q.nonce;
  bridge.fill(r);assert(GridV2::hostReplyValid(r,q));return r;
 }
};
static unsigned roleCount(const Bridge& b,Role r){unsigned c=0;for(unsigned i=0;i<b.count();++i)c+=b.at(i).role==r;return c;}
static bool split(const Bridge& b,unsigned a,unsigned c,unsigned d){return roleCount(b,Wifi2G)==a&&roleCount(b,Wifi5G)==c&&roleCount(b,Ble)==d;}

static void validators(){
 JobRequest q;q.bridge=BRIDGE;q.node=1;q.session=SESSION;q.challenge=9;q.nonce=5;q.capabilities=All;
 assert(GridV2::jobRequestValid(q,BRIDGE,SESSION,9));
 assert(!GridV2::jobRequestValid(q,BRIDGE,SESSION,0));      // consumed challenge
 assert(!GridV2::jobRequestValid(q,BRIDGE,SESSION,8));      // stale challenge
 assert(!GridV2::jobRequestValid(q,BRIDGE,SESSION+1,9));    // other bridge session
 JobRequest bad=q;bad.version=1;assert(!GridV2::jobRequestValid(bad,BRIDGE,SESSION,9));
 bad=q;bad.magic=0xc1;assert(!GridV2::jobRequestValid(bad,BRIDGE,SESSION,9)); // v1 job request magic
 bad=q;bad.capabilities=8;assert(!GridV2::jobRequestValid(bad,BRIDGE,SESSION,9));
 bad=q;bad.claimedRole=4;assert(!GridV2::jobRequestValid(bad,BRIDGE,SESSION,9));
 bad=q;bad.node=BRIDGE;assert(!GridV2::jobRequestValid(bad,BRIDGE,SESSION,9));
 bad=q;bad.nonce=0;assert(!GridV2::jobRequestValid(bad,BRIDGE,SESSION,9));
 // Replies: binding, status/role/lease consistency, capability, v1 bytes.
 JobReply r;r.bridge=BRIDGE;r.node=1;r.session=SESSION;r.challenge=9;r.nonce=5;
 r.status=GridV2::Assigned;r.role=Wifi5G;r.generation=3;r.epoch=1;r.leaseMs=GridV2::NODE_LEASE_MS;
 assert(GridV2::jobReplyValid(r,q));
 JobReply x=r;x.nonce=6;assert(!GridV2::jobReplyValid(x,q));
 x=r;x.generation=0;assert(!GridV2::jobReplyValid(x,q));
 x=r;x.leaseMs=30000;assert(!GridV2::jobReplyValid(x,q));
 x=r;x.reserved[1]=1;assert(!GridV2::jobReplyValid(x,q));
 x=r;x.status=GridV2::Standby;assert(!GridV2::jobReplyValid(x,q));
 x=r;x.status=GridV2::Guard;x.role=Standby;x.generation=0;x.leaseMs=0;assert(GridV2::jobReplyValid(x,q));
 x.epoch=0;assert(GridV2::jobReplyValid(x,q));x.status=9;assert(!GridV2::jobReplyValid(x,q));
 JobRequest bleOnly=q;bleOnly.capabilities=bit(Ble);assert(!GridV2::jobReplyValid(r,bleOnly)); // role outside capabilities
 x=r;x.magic=0xc2;x.version=1;assert(!GridV2::jobReplyValid(x,q));
 // Upload / ack.
 GridV2::SurveyUpload u;u.role=Wifi2G;u.node=1;u.session=SESSION;u.jobNonce=5;u.survey=77;u.nonce=8;u.generation=3;u.epoch=1;u.total=4;u.offset=3;u.count=1;
 assert(GridV2::uploadValid(u));
 GridV2::SurveyUpload v=u;v.count=3;assert(!GridV2::uploadValid(v));
 v=u;v.generation=0;assert(!GridV2::uploadValid(v));
 v=u;v.filtered=1;assert(!GridV2::uploadValid(v));v.role=Ble;assert(GridV2::uploadValid(v));
 v=u;v.total=GridV2::RECORD_CAP+1;assert(!GridV2::uploadValid(v));
 v=u;v.offset=5;assert(!GridV2::uploadValid(v));
 GridV2::SurveyAck a;a.role=u.role;a.node=u.node;a.session=u.session;a.jobNonce=u.jobNonce;a.survey=u.survey;a.nonce=u.nonce;a.generation=u.generation;a.total=4;a.next=4;a.complete=1;
 assert(GridV2::ackValid(a,u));
 GridV2::SurveyAck b=a;b.generation=4;assert(!GridV2::ackValid(b,u));
 b=a;b.complete=0;assert(!GridV2::ackValid(b,u));
 // Host reply structure.
 GridV2::HostRequest h;h.bridge=BRIDGE;h.controller=CYD;h.session=SESSION;h.challenge=4;h.nonce=2;h.profile=GridRun;h.flags=GridV2::HostGridBle;
 assert(GridV2::hostRequestValid(h,BRIDGE,SESSION,4));
 GridV2::HostRequest hb=h;hb.profile=5;assert(!GridV2::hostRequestValid(hb,BRIDGE,SESSION,4));
 hb=h;hb.flags=2;assert(!GridV2::hostRequestValid(hb,BRIDGE,SESSION,4));
 hb=h;hb.magic=0xe1;hb.version=1;assert(!GridV2::hostRequestValid(hb,BRIDGE,SESSION,4));
 GridV2::HostReply s;s.bridge=BRIDGE;s.controller=CYD;s.session=SESSION;s.challenge=4;s.nonce=2;s.epoch=1;s.workerCount=2;
 s.workers[0].worker=1;s.workers[0].generation=1;s.workers[0].role=Wifi2G;s.workers[0].capabilities=All;
 s.workers[1].worker=2;s.workers[1].generation=2;s.workers[1].role=Ble;s.workers[1].capabilities=bit(Ble);
 s.workers[1].flags=GridV2::SlotComplete;s.workers[1].survey=9;s.workers[1].surveyEpoch=1;s.workers[1].records=3;
 assert(GridV2::hostReplyValid(s,h));
 GridV2::HostReply t=s;t.workers[1].worker=1;assert(!GridV2::hostReplyValid(t,h));               // duplicate id
 t=s;t.workers[1].worker=0;assert(!GridV2::hostReplyValid(t,h));
 t=s;t.workers[1].role=Wifi5G;assert(!GridV2::hostReplyValid(t,h));                              // role outside caps
 t=s;t.workers[1].survey=0;assert(!GridV2::hostReplyValid(t,h));                                 // complete without survey
 t=s;t.workers[0].survey=5;assert(!GridV2::hostReplyValid(t,h));                                 // survey without complete
 t=s;t.workers[1].ageMs=GridV2::RETAIN_MS+1;assert(!GridV2::hostReplyValid(t,h));
 t=s;t.workers[1].role=Standby;assert(!GridV2::hostReplyValid(t,h));                             // standby cannot hold a survey
 t=s;t.workerCount=1;assert(!GridV2::hostReplyValid(t,h));                                       // data past count
 t=s;t.guard=1;assert(!GridV2::hostReplyValid(t,h));
 t=s;t.epoch=0;assert(!GridV2::hostReplyValid(t,h));
 t=s;t.nonce=3;assert(!GridV2::hostReplyValid(t,h));
 // Record paging bound to worker, survey and generation.
 GridV2::RecordRequest rq;rq.bridge=BRIDGE;rq.controller=CYD;rq.session=SESSION;rq.hostNonce=h.nonce;rq.worker=2;rq.survey=9;rq.nonce=11;rq.generation=2;rq.offset=0;
 assert(GridV2::recordRequestValid(rq,h));
 GridV2::RecordRequest rqb=rq;rqb.generation=0;assert(!GridV2::recordRequestValid(rqb,h));
 rqb=rq;rqb.hostNonce=99;assert(!GridV2::recordRequestValid(rqb,h));
 GridV2::RecordReply rp;rp.role=Ble;rp.bridge=BRIDGE;rp.controller=CYD;rp.session=SESSION;rp.hostNonce=h.nonce;rp.worker=2;rp.survey=9;rp.nonce=11;rp.generation=2;rp.offset=0;rp.total=3;rp.count=3;
 assert(GridV2::recordReplyValid(rp,rq,s.workers[1]));
 GridV2::RecordReply rpb=rp;rpb.generation=3;assert(!GridV2::recordReplyValid(rpb,rq,s.workers[1]));
 rpb=rp;rpb.count=2;assert(!GridV2::recordReplyValid(rpb,rq,s.workers[1]));
 rpb=rp;rpb.truncated=1;assert(!GridV2::recordReplyValid(rpb,rq,s.workers[1]));
 // Advert isolation.
 GridV2::Advert ad;ad.id=BRIDGE;ad.seq=1;assert(GridV2::advertValid(ad));
 ad.version=1;ad.kind=20;assert(!GridV2::advertValid(ad));
}

static void challenges(){
 Challenge c;assert(!c.consume(0));c.issue(42);assert(!c.consume(41));assert(c.consume(42));assert(!c.consume(42));
 c.issue(0);assert(c.value==1);
}

// Three-collector lifecycle from bridge boot through profile changes.
static void lifecycle(){
 Sim s;const uint32_t t0=1000;s.bridge.begin(t0);
 Node n1,n2,n3;
 // Boot guard: registrations counted, no assignments, host sees guard.
 s.renew(11,All,n1,t0+1000);s.renew(12,All,n2,t0+1100);s.renew(13,All,n3,t0+1200);
 assert(n1.role==Standby&&s.bridge.guarded()&&s.bridge.count()==3);
 assert(s.hostPoll(GridRun,true,t0+2000).guard==1);
 // Guard ends: first plan sees every registered worker and the desired profile.
 uint32_t t=t0+GUARD_MS;
 s.renew(11,All,n1,t);s.renew(12,All,n2,t);s.renew(13,All,n3,t);
 assert(!s.bridge.guarded()&&s.bridge.effective()==GridRun&&split(s.bridge,1,1,1));
 assert(n1.role!=Standby&&n2.role!=Standby&&n3.role!=Standby);
 assert(!s.bridge.settled());                                    // not yet echoed
 t+=3000;
 assert(!s.renew(11,All,n1,t)&&!s.renew(12,All,n2,t)&&!s.renew(13,All,n3,t)); // renewals keep snapshots
 auto h=s.hostPoll(GridRun,true,t);
 assert(s.bridge.settled()&&(h.flags&GridV2::HostSettled)&&h.workerCount==3&&!h.unmetMask);
 const uint32_t e1=s.bridge.epoch();
 // RF INTEL: only the BLE worker moves; others keep generation and snapshots.
 Node* bleNode=n1.role==Ble?&n1:n2.role==Ble?&n2:&n3;
 const uint32_t bleGen=bleNode->generation;
 s.hostPoll(RFIntel,true,t+100);
 assert(s.bridge.epoch()!=e1&&s.bridge.effective()==RFIntel&&split(s.bridge,1,2,0)+split(s.bridge,2,1,0)==1);
 assert(!s.bridge.settled());
 t+=3000;
 bool dropped[3]={s.renew(11,All,n1,t),s.renew(12,All,n2,t),s.renew(13,All,n3,t)};
 assert(dropped[0]+dropped[1]+dropped[2]==1&&bleNode->role!=Ble&&bleNode->generation!=bleGen);
 // Fence: the moved worker's old BLE generation is refused; the new one accepted.
 const uint64_t bleId=bleNode==&n1?11:bleNode==&n2?12:13;
 assert(!s.bridge.uploadAllowed(bleId,Ble,bleGen,t));
 assert(!s.bridge.uploadAllowed(bleId,bleNode->role,bleGen,t));
 assert(s.bridge.uploadAllowed(bleId,bleNode->role,bleNode->generation,t));
 t+=3000;s.renew(11,All,n1,t);s.renew(12,All,n2,t);s.renew(13,All,n3,t);
 assert(s.bridge.settled());
 // Same profile requested again: no epoch change, no churn.
 const uint32_t e2=s.bridge.epoch();s.hostPoll(RFIntel,false,t);assert(s.bridge.epoch()==e2); // gridBle ignored outside GRID RUN
 // GHOST: everyone to BLE.
 s.hostPoll(GhostSignal,true,t+10);t+=3000;
 s.renew(11,All,n1,t);s.renew(12,All,n2,t);s.renew(13,All,n3,t);
 assert(split(s.bridge,0,0,3)&&n1.role==Ble&&n2.role==Ble&&n3.role==Ble);
 // Back to GRID RUN with BLE off: 1/2/0 or 2/1/0.
 s.hostPoll(GridRun,false,t+10);t+=3000;
 s.renew(11,All,n1,t);s.renew(12,All,n2,t);s.renew(13,All,n3,t);
 assert(split(s.bridge,1,2,0)+split(s.bridge,2,1,0)==1&&s.bridge.effectiveGridBle()==false);
 // GRID RUN with BLE on.
 s.hostPoll(GridRun,true,t+10);t+=3000;
 s.renew(11,All,n1,t);s.renew(12,All,n2,t);s.renew(13,All,n3,t);
 assert(split(s.bridge,1,1,1));
 t+=3000;s.renew(11,All,n1,t);s.renew(12,All,n2,t);s.renew(13,All,n3,t);s.hostPoll(GridRun,true,t);
 assert(s.bridge.settled());

 // Wi-Fi collector lost during GRID RUN: BLE worker moves to cover Wi-Fi.
 Node* wifiLost=n1.role!=Ble?&n1:&n2;const uint64_t lostId=wifiLost==&n1?11:12;
 const Role lostRole=wifiLost->role;
 Node* bleN=n1.role==Ble?&n1:n2.role==Ble?&n2:&n3;const uint64_t bleN_id=bleN==&n1?11:bleN==&n2?12:13;
 Node* other=nullptr;uint64_t otherId=0;
 for(uint64_t id=11;id<=13;++id){Node* p=id==11?&n1:id==12?&n2:&n3;if(p!=wifiLost&&p!=bleN){other=p;otherId=id;}}
 const uint32_t lastSeen=t;
 for(int k=0;k<5;++k){t+=3000;s.renew(otherId,All,*other,t);s.renew(bleN_id,All,*bleN,t);s.hostPoll(GridRun,true,t);}
 assert(due(t,lastSeen+LEASE_MS)&&s.bridge.count()==2);
 assert(bleN->role==lostRole&&s.bridge.unmet()==bit(Ble));
 assert(wifiLost->expire(t)&&wifiLost->role==Standby&&wifiLost->generation==0);
 // Rejoin: fresh registration, takes BLE, survivors untouched.
 const Role otherRole=other->role;
 t+=1000;assert(s.renew(lostId,All,*wifiLost,t));
 assert(wifiLost->role==Ble&&other->role==otherRole&&bleN->role==lostRole&&split(s.bridge,1,1,1)&&!s.bridge.unmet());

 // Stale controller: no host poll for PROFILE_HOLD_MS -> fallback to IDLE.
 const uint32_t lastHost=t;const uint32_t ep=s.bridge.epoch();
 while(!due(t,lastHost+PROFILE_HOLD_MS)){t+=3000;s.renew(11,All,n1,t);s.renew(12,All,n2,t);s.renew(13,All,n3,t);
  if(!due(t,lastHost+PROFILE_HOLD_MS))assert(s.bridge.effective()==GridRun);}
 assert(s.bridge.effective()==Idle&&s.bridge.desiredProfile()==Idle&&s.bridge.controller()==0&&s.bridge.epoch()!=ep);
 assert(split(s.bridge,1,1,1)); // IDLE keeps the 1/1/1 layout: no churn
 // Epoch-only change: roles and generations unchanged, snapshots kept, but not
 // settled until every worker echoes the new epoch on its following renewal.
 // The fallback happened inside the last round, so each worker was told the
 // new epoch but has not echoed it yet.
 assert(!s.bridge.settled()&&n1.epoch==s.bridge.epoch());
 const uint32_t g1=n1.generation,g2=n2.generation,g3=n3.generation;
 t+=3000;assert(!s.renew(11,All,n1,t)&&!s.renew(12,All,n2,t)&&!s.renew(13,All,n3,t));
 assert(n1.generation==g1&&n2.generation==g2&&n3.generation==g3);
 assert(s.bridge.settled());
}

// Counters and millis() both wrap during operation.
static void wraparound(){
 Sim s;const uint32_t t0=0xFFFFA000u;s.bridge.begin(t0,0xFFFFFFF0u);
 Node n[3];uint32_t t=t0+1000;
 for(unsigned i=0;i<3;++i)s.renew(21+i,All,n[i],t);
 t=t0+GUARD_MS;assert(t<t0);                                     // millis wrapped
 for(unsigned i=0;i<3;++i)s.renew(21+i,All,n[i],t);
 assert(!s.bridge.guarded()&&split(s.bridge,1,1,1));
 const Profile seq[]={GhostSignal,GridRun,RFIntel,GhostSignal,NetIntel,Idle,GhostSignal,GridRun};
 for(Profile p:seq){
  s.hostPoll(p,true,t);t+=3000;
  for(unsigned i=0;i<3;++i){s.renew(21+i,All,n[i],t);assert(n[i].role==Standby||n[i].generation);}
  for(unsigned i=0;i<s.bridge.count();++i)assert(s.bridge.at(i).generation);
  assert(s.bridge.epoch());
 }
 // Lease deadline straddling the wrap.
 Node x;JobReply r;r.status=GridV2::Assigned;r.role=Wifi2G;r.generation=5;r.epoch=2;r.leaseMs=LEASE_MS;
 x.apply(r,0xFFFFF000u);
 assert(x.active(0xFFFFFFFFu)&&x.active(0x00002000u)&&!x.expire(0x00002000u));
 assert(x.expire(0xFFFFF000u+LEASE_MS)&&!x.active(0xFFFFF000u+LEASE_MS));
 uint32_t c=0xFFFFFFFFu;assert(advance(c)==1);
}

static void capacityAndCapabilities(){
 Sim s;s.bridge.begin(0);uint32_t t=GUARD_MS;
 Node n[7];
 for(unsigned i=0;i<6;++i)s.renew(31+i,All,n[i],t);
 JobReply r;s.renew(99,All,n[6],t,&r);
 assert(r.status==GridV2::Full&&n[6].role==Standby&&s.bridge.count()==6);
 // Incompatible: zero capabilities never registers; an existing worker reporting
 // zero is removed and its coverage replanned.
 Node z;s.renew(98,0,z,t,&r);assert(r.status==GridV2::Incompatible&&s.bridge.count()==6);
 s.renew(31,0,n[0],t,&r);assert(r.status==GridV2::Incompatible&&s.bridge.count()==5);
 // Now the seventh worker fits.
 s.renew(99,All,n[6],t,&r);assert(r.status!=GridV2::Full&&s.bridge.count()==6);
 // Capability change while assigned forces a fenced reassignment.
 Sim c;c.bridge.begin(0);t=GUARD_MS;Node a,b,d;
 c.hostPoll(GridRun,true,t);c.renew(41,All,a,t);c.renew(42,All,b,t);c.renew(43,All,d,t);
 Node* wifi=a.role==Wifi2G?&a:b.role==Wifi2G?&b:&d;const uint64_t wid=wifi==&a?41:wifi==&b?42:43;
 const uint32_t g=wifi->generation;
 assert(c.renew(wid,bit(Ble),*wifi,t+3000));
 assert(wifi->role==Ble&&wifi->generation!=g&&!c.bridge.uploadAllowed(wid,Wifi2G,g,t+3000));
 assert(c.bridge.unmet()==0||c.bridge.unmet()==bit(Ble)); // the displaced BLE worker covers Wi-Fi first
 assert(roleCount(c.bridge,Wifi2G)==1&&roleCount(c.bridge,Wifi5G)==1);
 // Single-capability hardware still gets its only job.
 Sim o;o.bridge.begin(0);t=GUARD_MS;Node only;o.hostPoll(RFIntel,true,t);
 o.renew(51,bit(Ble),only,t,&r);assert(r.status==GridV2::Standby&&only.role==Standby&&r.generation);
 o.hostPoll(GhostSignal,true,t);o.renew(51,bit(Ble),only,t+1,&r);assert(only.role==Ble);
}

// Bridge reboot: new session, guard, every old assignment discarded.
static void bridgeReboot(){
 Sim s;s.bridge.begin(0);uint32_t t=GUARD_MS;Node n;
 s.renew(61,All,n,t);const Role before=n.role;assert(before!=Standby);
 s.bridge.begin(t+500);
 assert(!s.bridge.uploadAllowed(61,n.role,n.generation,t+600));
 JobReply r;assert(s.renew(61,All,n,t+1000,&r));
 assert(r.status==GridV2::Guard&&n.role==Standby&&n.generation==0);
 t=t+500+GUARD_MS;s.renew(61,All,n,t);assert(n.role!=Standby&&n.generation);
}

// Node never uses a snapshot across generation, role or lease loss.
static void nodeSnapshots(){
 Node n;JobReply r;r.status=GridV2::Assigned;r.role=Wifi5G;r.generation=8;r.epoch=3;r.leaseMs=LEASE_MS;
 assert(n.apply(r,100));const uint32_t g=n.generation;
 assert(n.snapshotUsable(Wifi5G,g,200)&&!n.snapshotUsable(Wifi2G,g,200)&&!n.snapshotUsable(Wifi5G,g+1,200));
 r.epoch=4;assert(!n.apply(r,3000)&&n.epoch==4);                          // epoch change alone keeps snapshot
 r.generation=9;assert(n.apply(r,6000));                                   // same role, new generation: drop
 assert(!n.snapshotUsable(Wifi5G,8,6100));
 assert(!n.snapshotUsable(Wifi5G,9,6000+LEASE_MS));
 r.status=GridV2::Guard;r.role=Standby;r.generation=0;r.leaseMs=0;assert(n.apply(r,7000)&&n.role==Standby);
}

int main(){
 validators();challenges();lifecycle();wraparound();capacityAndCapabilities();bridgeReboot();nodeSnapshots();
 puts("grid_lease: PASS");
}
