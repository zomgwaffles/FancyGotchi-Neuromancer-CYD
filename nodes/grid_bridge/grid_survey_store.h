#pragma once
#include <string.h>
#include <initializer_list>
#include "grid_lease.h"
// P5.2C pure per-worker survey storage for the protocol v2 bridge. No radio,
// MAC, heap or clock access: callers pass millis(). Not used by any firmware;
// production remains on v1 until the coordinated P5.2F migration.
//
// v1 kept one buffer per role and reset it when a new upload began, so the
// host lost that role's last complete survey for the whole upload (and two
// collectors on one role would overwrite each other). Here each worker owns:
//  done     last complete survey, readable by the host, keyed by worker +
//           generation + survey id, aged from bridge receipt (completedAt).
//  staging  the survey being uploaded. Uploads span several connections (a
//           node sends <=4 pages per job renewal), so staging persists per
//           worker between connections. When the last page arrives it is
//           published atomically by swapping buffer ownership (no copy).
// Buffers come from a fixed pool. Pool >= 2*Workers never evicts. A smaller
// pool (>= Workers+1) evicts the least recently active staging of another
// worker when it runs out; that worker is told to restart. A done snapshot is
// never evicted to make room for staging.
//
// Callers must, before upload(): verify the MAC, GridV2::uploadValid(), the
// bridge fence Bridge::uploadAllowed(), and every record's own validity.
// Call sync() after any registry change (job request, tick, host poll) so
// data from a removed or reassigned worker generation is released.
namespace GridSurvey {
using GridV2::RECORD_CAP;using GridV2::RECORD_BYTES;using GridV2::RECORD_PAGE;using GridV2::RETAIN_MS;
constexpr unsigned BUFFER_BYTES=RECORD_CAP*RECORD_BYTES;  // 6656 B per survey buffer

enum Result : uint8_t {
 Rejected=0,   // inconsistent with the staged header, or no worker slot: send no ack
 Restart=1,    // bridge holds no staging for this survey: ack next=0, node restarts
 Accepted=2,   // page stored, duplicate, or gap: ack the bridge's next offset
 Published=3,  // last page stored; survey is now the worker's done snapshot
 Duplicate=4   // survey already published: ack complete, nothing changes
};
struct Ack {Result result=Rejected;uint16_t next=0;bool complete=false;};
struct Stats {uint32_t published=0,restarts=0,rejected=0,evicted=0,dropped=0,full=0;};

struct Meta {
 uint64_t survey=0;uint32_t generation=0,epoch=0,scanMs=0,at=0;
 uint16_t total=0,next=0,filtered=0;uint8_t role=0,truncated=0;int8_t buffer=-1;
 bool held() const {return buffer>=0;}
};
struct Slot {uint64_t worker=0;Meta done,staging;};

inline bool fresh(uint32_t now,uint32_t at){return (uint32_t)(now-at)<=RETAIN_MS;}

template<unsigned Workers,unsigned Buffers> class Store {
 static_assert(Workers>=1&&Workers<=GridV2::MAX_WORKERS,"worker slots bounded by the v2 registry");
 static_assert(Buffers>Workers&&Buffers<=2*Workers,"one done + at least one staging; 2*Workers never evicts");
 static_assert(Buffers<=127,"buffer index fits int8_t");
public:
 void clear(){for(auto& s:slots)s=Slot{};}
 // Release data for workers that left, were reassigned (generation changed),
 // during guard (bridge reboot), and anything older than RETAIN_MS.
 void sync(const GridLease::Bridge& b,uint32_t now){
  for(auto& s:slots){
   if(!s.worker)continue;
   const GridLease::Entry* e=b.guarded()?nullptr:entry(b,s.worker);
   if(s.done.held()&&(!e||e->generation!=s.done.generation||e->role!=s.done.role||!fresh(now,s.done.at))){s.done=Meta{};++stats.dropped;}
   if(s.staging.held()&&(!e||e->generation!=s.staging.generation||e->role!=s.staging.role||!fresh(now,s.staging.at))){s.staging=Meta{};++stats.dropped;}
   if(!s.done.held()&&!s.staging.held())s=Slot{};
  }
 }
 Ack upload(const GridV2::SurveyUpload& p,uint32_t now){
  Ack a;
  // Bounds backstop; callers have already applied GridV2::uploadValid().
  if(!p.node||!p.survey||!p.generation||p.total>RECORD_CAP||p.offset>p.total||p.count>RECORD_PAGE||unsigned(p.offset)+p.count>p.total){++stats.rejected;return a;}
  Slot* s=find(p.node);
  if(!s){s=find(0);if(!s){++stats.full;++stats.rejected;return a;}s->worker=p.node;}
  Meta& d=s->done;
  if(d.held()&&d.survey==p.survey&&d.generation==p.generation){
   if(d.total!=p.total||d.role!=p.role){++stats.rejected;return a;}
   a.result=Duplicate;a.next=d.total;a.complete=true;return a;
  }
  Meta* st=&s->staging;
  if(!(st->held()&&st->survey==p.survey&&st->generation==p.generation)){
   if(p.offset){++stats.restarts;release(s);a.result=Restart;return a;}
   const int8_t buf=st->held()?st->buffer:take(s);
   *st=Meta{};st->buffer=buf;st->survey=p.survey;st->generation=p.generation;st->epoch=p.epoch;
   st->scanMs=p.scanMs;st->total=p.total;st->filtered=p.filtered;st->role=p.role;st->truncated=p.truncated;
  }
  if(st->role!=p.role||st->total!=p.total||st->filtered!=p.filtered||st->scanMs!=p.scanMs||st->truncated!=p.truncated||st->epoch!=p.epoch){++stats.rejected;return a;}
  if(p.offset==st->next){
   memcpy(pool[st->buffer]+size_t(st->next)*RECORD_BYTES,p.data,size_t(p.count)*RECORD_BYTES);
   st->next=uint16_t(st->next+p.count);
  }
  st->at=now;
  if(st->next==st->total){
   s->done=*st;s->done.at=now;s->staging=Meta{};  // old done buffer returns to the pool
   ++stats.published;a.result=Published;a.next=s->done.total;a.complete=true;return a;
  }
  a.result=Accepted;a.next=st->next;return a;
 }
 // Fill the survey fields of an ack for an upload() that was not Rejected.
 static void ack(const GridV2::SurveyUpload& p,const Ack& r,GridV2::SurveyAck& out){
  out=GridV2::SurveyAck{};out.role=p.role;out.node=p.node;out.session=p.session;out.jobNonce=p.jobNonce;
  out.survey=p.survey;out.nonce=p.nonce;out.generation=p.generation;out.total=p.total;out.next=r.next;out.complete=r.complete;
 }
 // After Bridge::fill(): attach each worker's done snapshot when it matches
 // the worker's current generation and role and is within retention.
 void fill(GridV2::HostReply& r,uint32_t now) const {
  for(unsigned i=0;i<r.workerCount&&i<GridV2::MAX_WORKERS;++i){
   auto& w=r.workers[i];const Meta* d=snapshot(w.worker,w.generation,w.role,now);
   if(!d)continue;
   w.survey=d->survey;w.surveyEpoch=d->epoch;w.ageMs=now-d->at;w.records=d->total;
   w.flags|=GridV2::SlotComplete|(d->truncated?GridV2::SlotTruncated:0);
  }
 }
 // One record page for a MAC-verified, recordRequestValid() request. Refused
 // unless the worker's current generation still owns that exact survey.
 bool page(const GridV2::RecordRequest& q,const GridLease::Bridge& b,uint32_t now,GridV2::RecordReply& out) const {
  if(b.guarded())return false;
  const GridLease::Entry* e=entry(b,q.worker);
  if(!e||e->generation!=q.generation)return false;
  const Meta* d=snapshot(q.worker,q.generation,e->role,now);
  if(!d||d->survey!=q.survey||q.offset>d->total)return false;
  out=GridV2::RecordReply{};out.role=d->role;out.bridge=q.bridge;out.controller=q.controller;out.session=q.session;
  out.hostNonce=q.hostNonce;out.worker=q.worker;out.survey=q.survey;out.nonce=q.nonce;out.generation=q.generation;
  out.ageMs=now-d->at;out.offset=q.offset;out.total=d->total;out.truncated=d->truncated;
  const unsigned remaining=d->total-q.offset;out.count=uint8_t(remaining<RECORD_PAGE?remaining:RECORD_PAGE);
  memcpy(out.data,pool[d->buffer]+size_t(q.offset)*RECORD_BYTES,size_t(out.count)*RECORD_BYTES);
  return true;
 }
 // Test/diagnostic: every held buffer has exactly one owner, slots unique.
 bool consistent() const {
  unsigned owners[Buffers]={};
  for(unsigned i=0;i<Workers;++i){const Slot& s=slots[i];
   if(!s.worker&&(s.done.held()||s.staging.held()))return false;
   for(unsigned j=0;j<i;++j)if(s.worker&&s.worker==slots[j].worker)return false;
   for(const Meta* m:{&s.done,&s.staging})if(m->held()){if(unsigned(m->buffer)>=Buffers)return false;++owners[m->buffer];}
   if(s.staging.held()&&s.staging.next>=s.staging.total)return false;
  }
  for(unsigned i=0;i<Buffers;++i)if(owners[i]>1)return false;
  return true;
 }
 unsigned buffersInUse() const {unsigned n=0;for(const auto& s:slots)n+=s.done.held()+s.staging.held();return n;}
 const Slot* slotFor(uint64_t worker) const {for(const auto& s:slots)if(worker&&s.worker==worker)return &s;return nullptr;}
 Stats stats;
private:
 Slot slots[Workers];
 uint8_t pool[Buffers][BUFFER_BYTES];
 Slot* find(uint64_t worker){for(auto& s:slots)if(s.worker==worker)return &s;return nullptr;}
 static void release(Slot* s){if(!s->done.held()&&!s->staging.held())*s=Slot{};}
 static const GridLease::Entry* entry(const GridLease::Bridge& b,uint64_t id){
  for(unsigned i=0;i<b.count();++i)if(b.at(i).id==id)return &b.at(i);
  return nullptr;
 }
 const Meta* snapshot(uint64_t worker,uint32_t generation,uint8_t role,uint32_t now) const {
  const Slot* s=slotFor(worker);
  if(!s||!s->done.held()||!generation||role==GridScheduler::Standby)return nullptr;
  const Meta& d=s->done;
  return d.generation==generation&&d.role==role&&fresh(now,d.at)?&d:nullptr;
 }
 bool used(int8_t buf) const {
  for(const auto& s:slots)if(s.done.buffer==buf||s.staging.buffer==buf)return true;
  return false;
 }
 // Free buffer, else evict the least recently active staging of another
 // worker. Buffers > Workers guarantees one of the two exists.
 int8_t take(Slot* self){
  for(int8_t i=0;i<int8_t(Buffers);++i)if(!used(i))return i;
  Slot* victim=nullptr;
  for(auto& s:slots)if(&s!=self&&s.staging.held()&&(!victim||(int32_t)(s.staging.at-victim->staging.at)<0))victim=&s;
  const int8_t buf=victim->staging.buffer;victim->staging=Meta{};++stats.evicted;
  return buf;
 }
};
// Recommended bridge store: one slot per registry worker; 3 spare buffers so
// the actual three-collector inventory never evicts staging. Measured by
// tools/grid_survey_test.cpp; hardware heap check pending P5.2F.
using BridgeStore=Store<GridV2::MAX_WORKERS,GridV2::MAX_WORKERS+3>;
}
