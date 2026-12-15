#pragma once
#include "grid_protocol_v2.h"
// P5.2B pure lease/generation model for protocol v2. No radio, MAC, heap or
// clock access: callers pass millis() and act on the results. Not yet used by
// any firmware; production remains on v1 until the coordinated migration.
//
// Terms:
//  generation  per-worker assignment fence. Changes whenever that worker's
//              role changes (or it re-registers). Uploads must match it.
//  epoch       effective-profile generation. Changes whenever the effective
//              profile changes. Surveys record the epoch at scan start so the
//              CYD can tell a post-change observation from an older one.
//  acked       the worker's latest request echoed its current role,
//              generation and epoch, i.e. it is known to be running them.
//  settled     guard over, desired == effective, every live worker acked.
// Counters are 32-bit, skip 0 on wrap and are compared only for equality.
// All deadlines use wrap-safe signed differences.
namespace GridLease {
using namespace GridScheduler;
// GUARD_MS covers one full lease plus 10 s, so every node that held a lease
// before a bridge reboot has re-registered before the bridge assigns roles.
constexpr uint32_t LEASE_MS=GridV2::NODE_LEASE_MS, GUARD_MS=40000, PROFILE_HOLD_MS=45000;
inline bool due(uint32_t now,uint32_t deadline){return (int32_t)(now-deadline)>=0;}
inline uint32_t advance(uint32_t& c){if(++c==0)c=1;return c;}

// One signed request per issued challenge (replay protection per connection).
struct Challenge {
 uint64_t value=0;
 void issue(uint64_t v){value=v?v:1;}
 bool consume(uint64_t v){if(!value||v!=value)return false;value=0;return true;}
};

struct Entry {uint64_t id=0;uint8_t caps=0;Role role=Standby;uint32_t generation=0,leaseUntil=0;bool acked=false;};
struct Reply {GridV2::JobStatus status=GridV2::Standby;Role role=Standby;Profile profile=Idle;uint32_t generation=0,epoch=0,leaseMs=0;};

class Bridge {
public:
 // counterSeed lets tests start counters near wraparound; firmware passes 0.
 void begin(uint32_t now,uint32_t counterSeed=0){
  *this=Bridge{};bootAt=now;guard=true;generations=counterSeed;epochs=counterSeed;advance(epochs);
 }
 Reply worker(uint64_t id,uint8_t caps,uint8_t claimedRole,uint32_t claimedGeneration,uint32_t claimedEpoch,uint32_t now){
  Reply r;r.profile=effectiveProfile;
  if(!id){r.status=GridV2::Incompatible;return r;}
  refresh(now);
  int i=find(id);
  if(!GridV2::capsOk(caps)||!GridV2::roleOk(claimedRole)){
   if(i>=0){remove(unsigned(i));dirty=true;settle();}
   r.status=GridV2::Incompatible;return r;
  }
  if(i<0){
   if(n==MaxNodes){r.status=GridV2::Full;return r;}
   i=insert(id);Entry& e=entries[i];e.caps=caps;e.generation=advance(generations);
   // Authenticated claim from an earlier session: retention hint only.
   if(!guard&&GridV2::allowed(caps,claimedRole))e.role=Role(claimedRole);
   dirty=true;
  }else if(entries[i].caps!=caps){entries[i].caps=caps;dirty=true;}
  entries[i].leaseUntil=now+LEASE_MS;
  settle();
  Entry& e=entries[i];
  if(guard){r.status=GridV2::Guard;return r;}
  e.acked=claimedRole==e.role&&claimedGeneration==e.generation&&claimedEpoch==epochs;
  r.role=e.role;r.generation=e.generation;r.epoch=epochs;r.profile=effectiveProfile;
  r.status=e.role==Standby?GridV2::Standby:GridV2::Assigned;
  r.leaseMs=e.role==Standby?0:LEASE_MS;
  return r;
 }
 // Authenticated CYD poll: refresh (and possibly change) the desired profile.
 void host(uint64_t controller,Profile p,bool gridBle,uint32_t now){
  refresh(now);
  if(p!=GridRun)gridBle=true;
  controllerId=controller;controllerAt=now;hasController=true;desired=p;desiredBle=gridBle;
  settle();
 }
 void tick(uint32_t now){refresh(now);settle();}
 // Fence for survey pages: only the worker's current, unexpired assignment.
 bool uploadAllowed(uint64_t id,uint8_t role,uint32_t generation,uint32_t now) const {
  const int i=find(id);if(i<0||guard)return false;const Entry& e=entries[i];
  return e.role!=Standby&&e.role==role&&e.generation==generation&&!due(now,e.leaseUntil);
 }
 // Assignment view for a v2 host reply (identity fields copied from the
 // request by the caller). Survey fields are P5.2C per-worker storage.
 void fill(GridV2::HostReply& r) const {
  r.guard=guard;r.desiredProfile=desired;r.effectiveProfile=effectiveProfile;r.epoch=epochs;
  r.flags=(effectiveBle?GridV2::HostGridBle:0)|(settled()?GridV2::HostSettled:0);
  r.unmetMask=guard?0:unmetMask;r.workerCount=guard?0:uint8_t(n);
  for(unsigned i=0;i<GridV2::MAX_WORKERS;++i)r.workers[i]=GridV2::WorkerSlot{};
  if(guard)return;
  for(unsigned i=0;i<n;++i){auto& s=r.workers[i];const Entry& e=entries[i];
   s.worker=e.id;s.generation=e.generation;s.role=e.role;s.capabilities=e.caps;s.flags=e.acked?GridV2::SlotAcked:0;}
 }
 unsigned count() const {return n;}
 const Entry& at(unsigned i) const {return entries[i];}  // sorted by id
 bool guarded() const {return guard;}
 Profile desiredProfile() const {return desired;}
 bool desiredGridBle() const {return desiredBle;}
 Profile effective() const {return effectiveProfile;}
 bool effectiveGridBle() const {return effectiveBle;}
 uint32_t epoch() const {return epochs;}
 uint8_t unmet() const {return unmetMask;}
 uint64_t controller() const {return hasController?controllerId:0;}
 bool settled() const {
  if(guard||desired!=effectiveProfile||desiredBle!=effectiveBle)return false;
  for(unsigned i=0;i<n;++i)if(!entries[i].acked)return false;
  return true;
 }
private:
 Entry entries[MaxNodes];unsigned n=0;
 uint32_t bootAt=0,generations=0,epochs=0,controllerAt=0;uint64_t controllerId=0;
 bool guard=true,dirty=false,hasController=false,desiredBle=true,effectiveBle=true;
 Profile desired=Idle,effectiveProfile=Idle;uint8_t unmetMask=0;
 int find(uint64_t id) const {for(unsigned i=0;i<n;++i)if(entries[i].id==id)return int(i);return -1;}
 int insert(uint64_t id){unsigned i=n++;while(i&&entries[i-1].id>id){entries[i]=entries[i-1];--i;}entries[i]=Entry{};entries[i].id=id;return int(i);}
 void remove(unsigned i){for(;i+1<n;++i)entries[i]=entries[i+1];entries[--n]=Entry{};}
 // Time-driven state: guard end, worker expiry, stale-controller fallback.
 void refresh(uint32_t now){
  if(guard&&due(now,bootAt+GUARD_MS)){guard=false;dirty=true;}
  for(unsigned i=0;i<n;)if(due(now,entries[i].leaseUntil)){remove(i);dirty=true;}else ++i;
  if(hasController&&due(now,controllerAt+PROFILE_HOLD_MS)){hasController=false;desired=Idle;desiredBle=true;}
 }
 // Apply desired profile and replan. Assignments only change outside guard.
 void settle(){
  if(guard)return;
  if(desired!=effectiveProfile||desiredBle!=effectiveBle){
   effectiveProfile=desired;effectiveBle=desiredBle;advance(epochs);dirty=true;
   for(unsigned i=0;i<n;++i)entries[i].acked=false;
  }
  if(!dirty)return;
  dirty=false;
  Worker w[MaxNodes];
  for(unsigned i=0;i<n;++i){w[i].id=entries[i].id;w[i].capabilities=entries[i].caps;w[i].current=entries[i].role;}
  const Plan p=allocate(w,n,demand(effectiveProfile,effectiveBle));
  if(!p.valid)return;
  unmetMask=p.unmetMask;
  for(unsigned i=0;i<n;++i)if(p.roles[i]!=entries[i].role){entries[i].role=p.roles[i];advance(generations);entries[i].generation=generations;entries[i].acked=false;}
 }
};

// Node-side lease tracker. apply() returns true when any held survey snapshot
// must be dropped (assignment changed or lost); snapshots are tagged with the
// generation and epoch current when their scan started.
struct Node {
 Role role=Standby;Profile profile=Idle;uint32_t generation=0,epoch=0,deadline=0;
 bool apply(const GridV2::JobReply& r,uint32_t started){
  const bool keep=r.status==GridV2::Assigned&&r.role==role&&r.generation==generation;
  if(r.status==GridV2::Assigned||r.status==GridV2::Standby){
   role=Role(r.role);generation=r.generation;epoch=r.epoch;profile=Profile(r.profile);deadline=started+r.leaseMs;
  }else{role=Standby;generation=0;epoch=0;deadline=started;}
  return !keep;
 }
 bool expire(uint32_t now){
  if(role==Standby||!due(now,deadline))return false;
  role=Standby;generation=0;epoch=0;return true;
 }
 bool active(uint32_t now) const {return role!=Standby&&!due(now,deadline);}
 bool snapshotUsable(uint8_t snapRole,uint32_t snapGeneration,uint32_t now) const {
  return active(now)&&snapRole==role&&snapGeneration==generation;
 }
};

// Node connection pacing (P5.2F F7 fix). The bridge serves one connection at
// a time and stops advertising while connected, so every exchange costs the
// other nodes a chance to renew. Measured on hardware: nodes connecting every
// 2.5-3.7 s kept the bridge ~70% busy and leases expired. A node now connects
// only to deliver a finished survey (that exchange also renews), when its
// lease runs low, or quickly again after a failure while it holds a lease.
// Surveys are paced to one per SURVEY_PERIOD_MS (CYD freshness is 30 s).
// With the 30 s lease a node renews with RENEW_AHEAD_MS left, which leaves
// room for a full scan plus several retries while the bridge is busy.
constexpr uint32_t SURVEY_PERIOD_MS=8000,RENEW_AHEAD_MS=8000,
 STANDBY_RETRY_MS=2500,FAIL_RETRY_MS=900,LEASE_RETRY_MS=400,UPLOAD_DELAY_MS=200;
struct Pace {
 uint32_t nextExchange=0,nextSurvey=0;
 bool exchangeDue(uint32_t now) const {return due(now,nextExchange);}
 bool surveyDue(uint32_t now) const {return due(now,nextSurvey);}
 // After a job exchange. jitter: any random value (spreads the nodes).
 void exchanged(bool ok,const Node& n,bool uploadPending,uint32_t now,uint32_t jitter){
  if(!ok){nextExchange=now+(n.active(now)?LEASE_RETRY_MS+jitter%800:FAIL_RETRY_MS+jitter%1200);return;}
  if(!n.active(now)){nextExchange=now+STANDBY_RETRY_MS+jitter%1200;return;}   // standby/guard: ask for work
  if(uploadPending){nextExchange=now+UPLOAD_DELAY_MS+jitter%500;return;}      // resume a paged upload
  uint32_t at=n.deadline-RENEW_AHEAD_MS-jitter%1000;
  if((int32_t)(at-now)<(int32_t)STANDBY_RETRY_MS)at=now+STANDBY_RETRY_MS;
  nextExchange=at;
 }
 // A survey was frozen: deliver it soon; never later than already planned.
 void surveyReady(uint32_t now,uint32_t jitter){
  const uint32_t at=now+UPLOAD_DELAY_MS+jitter%500;
  if((int32_t)(at-nextExchange)<0)nextExchange=at;
 }
 // jitter keeps nodes with the same period from falling into step.
 void surveyStarted(uint32_t now,uint32_t jitter){nextSurvey=now+SURVEY_PERIOD_MS+jitter%1000;}
 // The lease is too short to start a survey: renew now.
 void renewNow(uint32_t now){nextExchange=now;}
};
}
