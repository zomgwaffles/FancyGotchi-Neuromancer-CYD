#pragma once
#include "grid_protocol_v2.h"
// P5.2D pure CYD-side profile control for protocol v2. No radio, MAC, UI or
// clock access: callers pass millis(). Not used by any firmware yet.
//
//  select()  CYD mode/tool/run state -> desired profile. Subpage navigation
//            inside one launcher program never changes it.
//  Poller    when to send the next authenticated host poll: soon after a
//            selection change (coalescing rapid navigation), otherwise the
//            existing 10-12 s rhythm, which keeps the bridge's 45 s
//            stale-controller hold from falling back to IDLE.
//  Window    logical observation window, opened whenever the selection
//            changes. It binds to the bridge session + epoch in which the
//            requested profile became effective, and accepts a survey only
//            if it was scanned in that epoch AND reached the bridge after the
//            window opened. Survey receipt is bounded conservatively as
//            (request sent) - ageMs, so it is never later than the truth.
//            Limitation: a scan that started shortly before the window opened
//            but completed after it is accepted when the epoch did not change
//            (e.g. a tool closed and reopened between two polls).
namespace GridProfile {
using GridScheduler::Profile;using GridScheduler::Role;
constexpr uint32_t FRESH_MS=30000;          // live-model freshness, as P5.1
constexpr uint32_t LINK_MS=30000;           // no valid reply this long -> Offline
constexpr uint32_t POLL_MS=10000;           // base interval; caller adds 0..2000 jitter
constexpr uint32_t CHANGE_DELAY_MS=500;     // coalesce navigation before polling
constexpr uint32_t MIN_GAP_MS=2000;         // never poll closer than this
inline bool due(uint32_t now,uint32_t at){return (int32_t)(now-at)>=0;}
inline bool before(uint32_t a,uint32_t b){return (int32_t)(a-b)<0;}

// Launcher program from main.cpp windowPage(toolPage) (0 GRID RUNNER,
// 2 launcher, 9 NET INTEL group, 16 GHOST SIGNAL; DATA VAULT and other pages
// use the idle profile). ProgRfIntel stays for the model and protocol, but no
// CYD page selects it since RF INTEL was retired from the UI (2026-12-04);
// its readouts moved to the SENSE/NET home CHANNELS view.
enum Program : uint8_t {NoProgram=0,ProgRfIntel=1,ProgNetIntel=2,ProgGhost=3};
inline Program programForWindow(uint8_t windowPage){
 switch(windowPage){case 9:return ProgNetIntel;case 16:return ProgGhost;default:return NoProgram;}
}
struct Inputs {bool runActive=false;bool gridBle=true;Program program=NoProgram;};
struct Selection {
 Profile profile=GridScheduler::Idle;bool gridBle=true;
 bool operator==(const Selection& o) const {return profile==o.profile&&gridBle==o.gridBle;}
 bool operator!=(const Selection& o) const {return !(*this==o);}
};
// An active GRID RUN takes precedence (the UI already requires stopping the
// run before entering SENSE/NET). gridBle only matters for GRID RUN and is
// normalized to true elsewhere, matching GridLease::Bridge::host().
inline Selection select(const Inputs& in){
 Selection s;
 if(in.runActive){s.profile=GridScheduler::GridRun;s.gridBle=in.gridBle;return s;}
 switch(in.program){
 case ProgRfIntel:s.profile=GridScheduler::RFIntel;break;
 case ProgNetIntel:s.profile=GridScheduler::NetIntel;break;
 case ProgGhost:s.profile=GridScheduler::GhostSignal;break;
 default:s.profile=GridScheduler::Idle;break;
 }
 return s;
}
// Roles the window waits for: those the profile requires (minimum > 0).
inline uint8_t requiredRoles(const Selection& s){
 const auto d=GridScheduler::demand(s.profile,s.gridBle);uint8_t m=0;
 for(unsigned i=0;i<3;++i)if(d.minimum[i])m|=uint8_t(1u<<i);
 return m;
}

struct Poller {
 uint32_t last=0,next=0;bool polled=false;
 void begin(uint32_t now){*this=Poller{};next=now;}
 bool ready(uint32_t now) const {return due(now,next);}
 // Call after every poll attempt (success or failure); jitter in 0..2000.
 void sent(uint32_t now,uint32_t jitter){last=now;polled=true;next=now+POLL_MS+(jitter>2000?2000:jitter);}
 // Selection changed: poll soon, but never closer than MIN_GAP_MS to the last.
 void changed(uint32_t now){
  uint32_t at=now+CHANGE_DELAY_MS;
  if(polled&&before(at,last+MIN_GAP_MS))at=last+MIN_GAP_MS;
  if(before(at,next))next=at;
 }
};

enum State : uint8_t {
 Offline=0,    // no valid host reply within LINK_MS
 Switching=1,  // bridge guard, or requested profile not yet effective
 Acquiring=2,  // effective, but no in-window survey yet for a required role
 Partial=3,    // some required roles in-window and fresh, or unmet/truncated
 Live=4,       // every required role fresh in-window, none truncated, none unmet
 Stale=5       // had in-window surveys, none fresh any more
};

class Window {
public:
 // Link status (last valid reply) is not window state and survives open().
 void open(const Selection& s,uint32_t now){
  const bool r=replied;const uint32_t at=replyAt;
  *this=Window{};sel=s;openedAt=now;required=requiredRoles(s);replied=r;replyAt=at;
 }
 // Apply a MAC-verified, hostReplyValid() reply; sentAt is when the request
 // was written (before the bridge computed ageMs).
 void observe(const GridV2::HostReply& r,uint32_t sentAt,uint32_t now){
  replied=true;replyAt=now;guard=r.guard;settled=(r.flags&GridV2::HostSettled)!=0;unmet=r.unmetMask&required;
  const bool ble=(r.flags&GridV2::HostGridBle)!=0;
  effective=!r.guard&&r.effectiveProfile==sel.profile&&(sel.profile!=GridScheduler::GridRun||ble==sel.gridBle);
  if(!effective)return;
  // First bind, or the profile was lost and re-established (stale-controller
  // fallback, bridge reboot): start acquiring again in the new epoch.
  if(!bound||r.session!=session||r.epoch!=epoch){bound=true;session=r.session;epoch=r.epoch;roles=RoleView{};seen=false;}
  RoleView next;
  for(unsigned i=0;i<r.workerCount&&i<GridV2::MAX_WORKERS;++i){
   const auto& w=r.workers[i];
   if(!accepts(w,r.session,sentAt))continue;
   const unsigned j=unsigned(w.role)-1;const uint32_t at=sentAt-w.ageMs;
   if(!(next.mask&(1u<<j))||before(next.at[j],at))next.at[j]=at;
   next.mask|=uint8_t(1u<<j);if(w.flags&GridV2::SlotTruncated)next.truncated|=uint8_t(1u<<j);
  }
  roles=next;if(next.mask)seen=true;
 }
 // True when a worker slot's survey belongs to this window (for ingestion).
 bool accepts(const GridV2::WorkerSlot& w,uint64_t replySession,uint32_t sentAt) const {
  return (w.flags&GridV2::SlotComplete)&&admits(replySession,w.surveyEpoch,w.role,sentAt-w.ageMs);
 }
 // Same test for a survey already cached on the CYD (P5.2E): bridge session,
 // survey epoch, role and receipt bound (CYD clock) recorded when it was pulled.
 bool admits(uint64_t surveySession,uint32_t surveyEpoch,uint8_t role,uint32_t receivedAt) const {
  if(!bound||surveySession!=session||surveyEpoch!=epoch)return false;
  if(role<GridScheduler::Wifi2G||role>GridScheduler::Ble||!(required&GridScheduler::roleBit(Role(role))))return false;
  return !before(receivedAt,openedAt);
 }
 State state(uint32_t now) const {
  if(!replied||due(now,replyAt+LINK_MS+1))return Offline;
  if(!effective)return Switching;
  const uint8_t fresh=freshRoles(now);
  if(!fresh)return seen?Stale:Acquiring;
  if(fresh==required&&!unmet&&!(roles.truncated&fresh))return Live;
  return Partial;
 }
 uint8_t freshRoles(uint32_t now) const {
  uint8_t m=0;for(unsigned j=0;j<3;++j)if((roles.mask&(1u<<j))&&!due(now,roles.at[j]+FRESH_MS+1))m|=uint8_t(1u<<j);
  return m;
 }
 const Selection& selection() const {return sel;}
 uint8_t requiredMask() const {return required;}
 uint8_t unmetMask() const {return unmet;}
 bool bridgeSettled() const {return settled;}
 bool isBound() const {return bound;}
 uint32_t boundEpoch() const {return epoch;}
private:
 struct RoleView {uint8_t mask=0,truncated=0;uint32_t at[3]={};};
 Selection sel;RoleView roles;uint64_t session=0;
 uint32_t openedAt=0,replyAt=0,epoch=0;uint8_t required=0,unmet=0;
 bool replied=false,guard=false,settled=false,effective=false,bound=false,seen=false;
};

// Ties selection, poll timing and the window together for the CYD loop.
class Controller {
public:
 void begin(const Inputs& in,uint32_t now){current=select(in);window.open(current,now);poller.begin(now);}
 // Call every loop; returns true when the selection changed (new window).
 bool update(const Inputs& in,uint32_t now){
  const Selection s=select(in);
  if(s==current)return false;
  current=s;window.open(s,now);poller.changed(now);return true;
 }
 // Fill the v2 host request's desired profile fields.
 void request(GridV2::HostRequest& q) const {
  q.profile=current.profile;q.flags=current.profile==GridScheduler::GridRun&&!current.gridBle?0:GridV2::HostGridBle;
 }
 const Selection& selection() const {return current;}
 Window window;Poller poller;
private:
 Selection current;
};
}
