#pragma once
#include <string.h>
#include "grid_profile.h"
// P5.2E pure CYD-side ingestion of protocol v2 per-worker surveys. No radio,
// MAC, heap, SD or UI access: callers pass millis(). Not used by firmware yet.
//
// Replaces the fixed role slots (cached[3] in fg_dualcore.cpp) with a bounded
// cache of per-worker snapshots, so two collectors on one band never
// overwrite each other. A snapshot is identified by bridge, session, worker,
// generation and survey; it is admitted only through GridProfile::Window
// (current window epoch, a role the profile requires, received after the
// window opened) and is dropped when the worker leaves, changes generation
// or role, the window no longer admits it, or it is older than RETAIN_MS.
//
// Caller order per authenticated connection (single thread / one mutex):
//   window.observe(reply,sentAt,now); cache.sync(reply,window,now);
//   while((i=cache.plan(reply,window,sentAt,now,tried))>=0){tried|=1<<i;
//     cache.begin(reply,unsigned(i),window,sentAt);
//     for each verified page (recordReplyValid): cache.page(page);
//     cache.finish(); }
// and cache.retire(window,now) whenever the selection changes without a reply.
//
// Reads: role() per-role coverage (profile-disabled, unmet, missing, stale,
// partial, fresh), unite() exact Wi-Fi BSSID / BLE address+type union over
// fresh snapshots, strongest() Wi-Fi record, record() identity-checked copy
// for cursors. Remote snapshots never feed local frame/dwell counters.
namespace GridIngest {
using GridScheduler::Role;using GridScheduler::Wifi2G;using GridScheduler::Wifi5G;using GridScheduler::Ble;
constexpr unsigned RECORD_BYTES=GridV2::RECORD_BYTES,RECORD_CAP=GridV2::RECORD_CAP;
constexpr uint32_t FRESH_MS=GridProfile::FRESH_MS,RETAIN_MS=GridV2::RETAIN_MS;
constexpr uint8_t WIFI_ROLES=(1u<<(Wifi2G-1))|(1u<<(Wifi5G-1)),BLE_ROLES=1u<<(Ble-1);

// Exact identity bytes: Wi-Fi BSSID (6), BLE address + address type (7).
inline unsigned keyBytes(uint8_t role){return role==Ble?7u:6u;}
// Record layouts as deployed firmware validates them: Wi-Fi DualAP
// (BSSID[6], SSID[33], RSSI, channel; dualAPValid + band split) and BLE
// (fg_ghost_view.h decode).
inline bool recordValid(uint8_t role,const uint8_t* d){
 bool nz=false;for(unsigned i=0;i<6;++i)nz|=d[i]!=0;
 if(!nz)return false;
 if(role==Ble){const int8_t rssi=(int8_t)d[7];return d[6]<=3&&rssi<=0&&!(d[8]&~3u)&&!d[35];}
 if(role!=Wifi2G&&role!=Wifi5G)return false;
 const int8_t rssi=(int8_t)d[39];const uint8_t ch=d[40];
 if((d[0]&1)||d[38]||rssi>0||!ch||ch>177)return false;
 return role==Wifi2G?ch<=14:ch>14;
}
// Roles the selected profile asks for at all (weight > 0). Anything else is
// profile-disabled, which the UI must show differently from a missing role.
inline uint8_t enabledRoles(const GridProfile::Selection& s){
 const auto d=GridScheduler::demand(s.profile,s.gridBle);uint8_t m=0;
 for(unsigned i=0;i<3;++i)if(d.weight[i])m|=uint8_t(1u<<i);
 return m;
}

struct Meta {
 uint64_t bridge=0,session=0,worker=0,survey=0;
 uint32_t generation=0,epoch=0,receivedAt=0; // receivedAt: CYD clock, never later than the bridge receipt
 uint16_t records=0;uint8_t role=0;bool truncated=false;
};
inline bool same(const Meta& a,const Meta& b){
 return a.bridge==b.bridge&&a.session==b.session&&a.worker==b.worker&&a.generation==b.generation&&a.survey==b.survey;
}
inline uint32_t age(const Meta& m,uint32_t now){return now-m.receivedAt;}

template<size_t N,unsigned Len> struct KeyUnion {
 uint8_t keys[N][Len];size_t count=0;bool overflow=false;
 void clear(){count=0;overflow=false;}
 // True only for a new key; a full union sets overflow (counts become a lower bound).
 bool add(const uint8_t* k){
  for(size_t i=0;i<count;++i)if(!memcmp(keys[i],k,Len))return false;
  if(count==N){overflow=true;return false;}
  memcpy(keys[count++],k,Len);return true;
 }
};

enum Coverage : uint8_t {
 Disabled=0,  // profile does not ask for this role
 Unmet=1,     // asked for, but the bridge has no capable worker
 Missing=2,   // asked for and staffed, no admitted snapshot yet
 Stale=3,     // admitted snapshots, none fresh
 Partial=4,   // fresh, but a fresh snapshot is truncated
 Fresh=5
};
struct RoleStatus {
 Coverage coverage=Disabled;
 uint8_t assigned=0,snapshots=0,fresh=0; // workers on the role in the last reply; cached; cached and fresh
 uint16_t records=0;                     // records across fresh snapshots (before union)
 uint32_t newestAgeMs=0;                 // valid when snapshots > 0
};
enum Result : uint8_t {Ok=0,Committed,Idle,Mismatch,Invalid,Duplicate,Incomplete,Full};
struct Stats {uint32_t committed=0,aborted=0,invalid=0,duplicate=0,full=0,retired=0,evicted=0;};

template<unsigned Slots> class Cache {
 static_assert(Slots>=1&&Slots<=GridV2::MAX_WORKERS,"slot count");
public:
 static constexpr unsigned Buffers=Slots+1; // one staging buffer: a pull never disturbs a published snapshot
 Cache(){clear();}
 void clear(){for(auto& e:entries)e=Entry{};staging=Staging{};for(auto& a:assigned)a=0;rotate=0;}

 // After window.observe(r,...): drop snapshots whose worker left the reply or
 // changed generation/role, any other bridge or session, then retire().
 void sync(const GridV2::HostReply& r,const GridProfile::Window& w,uint32_t now){
  for(auto& a:assigned)a=0;
  for(unsigned i=0;i<r.workerCount&&i<GridV2::MAX_WORKERS;++i)
   if(r.workers[i].role>=Wifi2G&&r.workers[i].role<=Ble)++assigned[r.workers[i].role-1];
  for(auto& e:entries)if(e.used&&!current(r,e.meta,false))drop(e);
  if(staging.active&&!current(r,staging.meta,true))abort();
  retire(w,now);
 }
 // Window or age changes alone (selection changed, time passed).
 void retire(const GridProfile::Window& w,uint32_t now){
  for(auto& e:entries)if(e.used&&!keep(w,e.meta,now))drop(e);
  if(staging.active&&!keep(w,staging.meta,now))abort();
 }
 // Next reply index to pull, or -1. Missing roles first, then workers with
 // no snapshot, then the oldest snapshot; ties rotate. A survey already held
 // or one that could not be stored is never chosen.
 int plan(const GridV2::HostReply& r,const GridProfile::Window& w,uint32_t sentAt,uint32_t now,uint8_t tried) const {
  const uint8_t covered=freshMask(now);const unsigned n=r.workerCount<GridV2::MAX_WORKERS?r.workerCount:GridV2::MAX_WORKERS;
  int best=-1;unsigned bestRank=0;uint32_t bestAge=0;
  for(unsigned k=0;k<n;++k){
   const unsigned i=(rotate+k)%n;const auto& s=r.workers[i];
   if((tried&(1u<<i))||!w.accepts(s,r.session,sentAt)||!fits(s.role,s.worker))continue;
   const int e=entryFor(s.worker);
   if(e>=0&&entries[e].meta.generation==s.generation&&entries[e].meta.survey==s.survey)continue;
   const bool missing=!(covered&(1u<<(s.role-1)));
   // More workers than slots: never evict a fresh snapshot just to hold
   // another worker of a role that is already covered (no churn).
   if(e<0&&freeEntry()<0&&!missing&&fresh(unsigned(victim(s.role)),now))continue;
   const unsigned rank=missing?3:e<0?2:1;
   const uint32_t a=e<0?0:age(entries[e].meta,now);
   if(best<0||rank>bestRank||(rank==bestRank&&a>bestAge)){best=int(i);bestRank=rank;bestAge=a;}
  }
  return best;
 }
 // Start pulling reply slot i (discarding any unfinished pull).
 bool begin(const GridV2::HostReply& r,unsigned i,const GridProfile::Window& w,uint32_t sentAt){
  if(staging.active)abort();
  if(i>=r.workerCount||i>=GridV2::MAX_WORKERS)return false;
  const auto& s=r.workers[i];
  if(!w.accepts(s,r.session,sentAt)||!fits(s.role,s.worker))return false;
  Staging g;g.meta.bridge=r.bridge;g.meta.session=r.session;g.meta.worker=s.worker;g.meta.survey=s.survey;
  g.meta.generation=s.generation;g.meta.epoch=s.surveyEpoch;g.meta.receivedAt=sentAt-s.ageMs;
  g.meta.records=s.records;g.meta.role=s.role;g.meta.truncated=(s.flags&GridV2::SlotTruncated)!=0;
  g.buf=freeBuffer();g.lastAge=s.ageMs;g.active=true;staging=g;rotate=(i+1)%r.workerCount;
  return true;
 }
 // One record page that already passed MAC + recordReplyValid. Any fault
 // discards the pull; the previous snapshot for that worker stays readable.
 Result page(const GridV2::RecordReply& p){
  if(!staging.active)return Idle;
  const Meta& m=staging.meta;
  if(p.bridge!=m.bridge||p.session!=m.session||p.worker!=m.worker||p.survey!=m.survey||p.generation!=m.generation||p.role!=m.role
     ||p.total!=m.records||p.offset!=staging.next||p.truncated!=(m.truncated?1:0)||p.count>GridV2::RECORD_PAGE||p.offset+p.count>m.records
     ||(int32_t)(p.ageMs-staging.lastAge)<0){abort();return Mismatch;}
  uint8_t* buf=pool[staging.buf];const unsigned kb=keyBytes(m.role);
  for(unsigned i=0;i<p.count;++i){
   if(!recordValid(m.role,p.data[i])){++stats.invalid;abort();return Invalid;}
   for(unsigned j=0;j<unsigned(p.offset)+i;++j)if(!memcmp(buf+j*RECORD_BYTES,p.data[i],kb)){++stats.duplicate;abort();return Duplicate;}
   memcpy(buf+(p.offset+i)*RECORD_BYTES,p.data[i],RECORD_BYTES);
  }
  staging.next=uint16_t(staging.next+p.count);staging.lastAge=p.ageMs;
  return Ok;
 }
 // Publish a complete pull: replaces the worker's snapshot, else takes a free
 // slot, else evicts the oldest snapshot of a role held twice or of the same role.
 Result finish(){
  if(!staging.active)return Idle;
  if(staging.next!=staging.meta.records){abort();return Incomplete;}
  int e=entryFor(staging.meta.worker);
  if(e<0)e=freeEntry();
  if(e<0){e=victim(staging.meta.role);if(e>=0)++stats.evicted;}
  if(e<0){++stats.full;abort();return Full;}
  entries[e].meta=staging.meta;entries[e].buf=staging.buf;entries[e].used=true;
  staging=Staging{};++stats.committed;
  return Committed;
 }

 // ---- reads ----
 const Meta* meta(unsigned slot) const {return slot<Slots&&entries[slot].used?&entries[slot].meta:nullptr;}
 bool fresh(unsigned slot,uint32_t now) const {return meta(slot)&&age(entries[slot].meta,now)<=FRESH_MS;}
 // Copy one record only while the slot still holds the expected snapshot.
 bool record(unsigned slot,const Meta& expected,uint16_t index,uint8_t (&out)[RECORD_BYTES]) const {
  const Meta* m=meta(slot);
  if(!m||!same(*m,expected)||index>=m->records)return false;
  memcpy(out,pool[entries[slot].buf]+index*RECORD_BYTES,RECORD_BYTES);return true;
 }
 uint8_t freshMask(uint32_t now) const {
  uint8_t m=0;for(unsigned i=0;i<Slots;++i)if(fresh(i,now))m|=uint8_t(1u<<(entries[i].meta.role-1));
  return m;
 }
 RoleStatus role(Role r,const GridProfile::Window& w,uint32_t now) const {
  RoleStatus s;const uint8_t b=uint8_t(1u<<(r-1));bool truncated=false;
  s.assigned=assigned[r-1];
  for(unsigned i=0;i<Slots;++i){
   const Meta* m=meta(i);if(!m||m->role!=r)continue;
   const uint32_t a=age(*m,now);
   if(!s.snapshots||a<s.newestAgeMs)s.newestAgeMs=a;
   ++s.snapshots;
   if(a<=FRESH_MS){++s.fresh;s.records=uint16_t(s.records+m->records);truncated|=m->truncated;}
  }
  if(!(enabledRoles(w.selection())&b))s.coverage=Disabled;
  else if(s.fresh)s.coverage=truncated?Partial:Fresh;
  else if(s.snapshots)s.coverage=Stale;
  else if(w.unmetMask()&b)s.coverage=Unmet;
  else s.coverage=Missing;
  return s;
 }
 // Exact union of fresh snapshots of the given roles whose key length is Len
 // (6: Wi-Fi BSSID; 7: BLE address + type). Returns records visited.
 template<size_t N,unsigned Len> unsigned unite(uint8_t roleMask,uint32_t now,KeyUnion<N,Len>& u) const {
  unsigned visited=0;
  for(unsigned i=0;i<Slots;++i){
   const Meta* m=meta(i);
   if(!m||!fresh(i,now)||!(roleMask&(1u<<(m->role-1)))||keyBytes(m->role)!=Len)continue;
   for(unsigned j=0;j<m->records;++j){u.add(pool[entries[i].buf]+j*RECORD_BYTES);++visited;}
  }
  return visited;
 }
 // Strongest fresh Wi-Fi record (highest RSSI; first seen wins ties).
 bool strongest(uint32_t now,uint8_t (&out)[RECORD_BYTES]) const {
  bool any=false;int8_t best=0;
  for(unsigned i=0;i<Slots;++i){
   const Meta* m=meta(i);
   if(!m||!fresh(i,now)||!(WIFI_ROLES&(1u<<(m->role-1))))continue;
   for(unsigned j=0;j<m->records;++j){
    const uint8_t* d=pool[entries[i].buf]+j*RECORD_BYTES;const int8_t rssi=(int8_t)d[39];
    if(!any||rssi>best){any=true;best=rssi;memcpy(out,d,RECORD_BYTES);}
   }
  }
  return any;
 }
 unsigned count() const {unsigned n=0;for(const auto& e:entries)n+=e.used;return n;}
 bool pulling() const {return staging.active;}
 const Stats& counters() const {return stats;}
 // Invariant check for fixtures: buffers owned at most once.
 bool consistent() const {
  unsigned owners[Buffers]={};
  for(const auto& e:entries)if(e.used){if(e.buf>=Buffers)return false;++owners[e.buf];}
  if(staging.active){if(staging.buf>=Buffers)return false;++owners[staging.buf];}
  for(unsigned b=0;b<Buffers;++b)if(owners[b]>1)return false;
  return true;
 }
private:
 struct Entry {Meta meta;uint8_t buf=0;bool used=false;};
 struct Staging {Meta meta;uint8_t buf=0;uint16_t next=0;uint32_t lastAge=0;bool active=false;};
 Entry entries[Slots];Staging staging;
 uint8_t pool[Buffers][RECORD_CAP*RECORD_BYTES];
 uint8_t assigned[3];unsigned rotate=0;Stats stats;

 bool keep(const GridProfile::Window& w,const Meta& m,uint32_t now) const {
  return w.admits(m.session,m.epoch,m.role,m.receivedAt)&&age(m,now)<=RETAIN_MS;
 }
 // Worker still present in the reply with the same generation and role
 // (and, for an in-flight pull, still offering that survey).
 static bool current(const GridV2::HostReply& r,const Meta& m,bool exact){
  if(r.bridge!=m.bridge||r.session!=m.session)return false;
  for(unsigned i=0;i<r.workerCount&&i<GridV2::MAX_WORKERS;++i){
   const auto& s=r.workers[i];if(s.worker!=m.worker)continue;
   return s.generation==m.generation&&s.role==m.role&&(!exact||((s.flags&GridV2::SlotComplete)&&s.survey==m.survey));
  }
  return false;
 }
 void drop(Entry& e){e=Entry{};++stats.retired;}
 void abort(){staging=Staging{};++stats.aborted;}
 int entryFor(uint64_t worker) const {for(unsigned i=0;i<Slots;++i)if(entries[i].used&&entries[i].meta.worker==worker)return int(i);return -1;}
 int freeEntry() const {for(unsigned i=0;i<Slots;++i)if(!entries[i].used)return int(i);return -1;}
 uint8_t freeBuffer() const {
  for(unsigned b=0;b<Buffers;++b){
   bool owned=false;for(const auto& e:entries)owned|=e.used&&e.buf==b;
   if(!owned)return uint8_t(b);
  }
  return 0; // unreachable: Slots entries cannot own Slots+1 buffers
 }
 int victim(uint8_t role) const {
  unsigned perRole[3]={};
  for(const auto& e:entries)if(e.used)++perRole[e.meta.role-1];
  int v=-1;
  for(unsigned i=0;i<Slots;++i){
   const auto& e=entries[i];if(!e.used)continue;
   if(e.meta.role!=role&&perRole[e.meta.role-1]<2)continue;
   if(v<0||GridProfile::before(e.meta.receivedAt,entries[v].meta.receivedAt))v=int(i);
  }
  return v;
 }
 bool fits(uint8_t role,uint64_t worker) const {return entryFor(worker)>=0||freeEntry()>=0||victim(role)>=0;}
};
// Same peak as the v1 path today (three 6,656 B role caches + one staging
// allocation), but static and per worker. Measured in the host fixture.
using CydCache=Cache<3>;
}
