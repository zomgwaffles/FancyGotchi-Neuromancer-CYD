#pragma once
#include "grid_ingest.h"
// P5.2F F1: pure per-entry read facade over GridIngest::Cache for the CYD
// record consumers (RF INTEL, APDB, run intel, GHOST, array status). Replaces
// the per-role FGArrayRecords::status/record(role) reads (removed in F5). No radio,
// lock or heap here: fg_dualcore.cpp wraps every call in its own lock, and
// consumers copy one record at a time (no long scans under the lock).
//
//   n=entries(cache,now,roleMask,list,cap);   identities + live age
//   record(cache,list[i],index,raw);           false once that snapshot is replaced
//   Cursors<N>: per-worker read progress, so each survey is consumed once even
//   when several workers share a role or a snapshot moves between slots.
namespace GridCydRecords {
using GridIngest::Meta;using GridIngest::RECORD_BYTES;

struct Snapshot {
 uint64_t bridge=0,session=0,worker=0,survey=0;
 uint32_t generation=0,epoch=0,ageMs=0;
 uint16_t count=0;uint8_t role=0,slot=0;
 bool valid=false,truncated=false,fresh=false;
};
// Same survey from the same worker assignment on the same bridge session.
inline bool same(const Snapshot& a,const Snapshot& b){
 return a.valid&&b.valid&&a.bridge==b.bridge&&a.session==b.session&&a.worker==b.worker&&a.generation==b.generation&&a.survey==b.survey;
}
inline Meta meta(const Snapshot& s){
 Meta m;m.bridge=s.bridge;m.session=s.session;m.worker=s.worker;m.survey=s.survey;m.generation=s.generation;
 m.epoch=s.epoch;m.records=s.count;m.role=s.role;m.truncated=s.truncated;return m;
}

// Cached snapshots whose role is in roleMask (bit role-1), ordered by worker id
// so consumers see a stable order whatever slot a snapshot occupies.
template<unsigned S> unsigned entries(const GridIngest::Cache<S>& c,uint32_t now,uint8_t roleMask,Snapshot* out,unsigned cap){
 unsigned n=0;
 for(unsigned i=0;i<S;++i){
  const Meta* m=c.meta(i);
  if(!m||m->role<GridScheduler::Wifi2G||m->role>GridScheduler::Ble||!(roleMask&(1u<<(m->role-1))))continue;
  Snapshot s;s.bridge=m->bridge;s.session=m->session;s.worker=m->worker;s.survey=m->survey;s.generation=m->generation;
  s.epoch=m->epoch;s.ageMs=GridIngest::age(*m,now);s.count=m->records;s.role=m->role;s.slot=uint8_t(i);
  s.valid=true;s.truncated=m->truncated;s.fresh=c.fresh(i,now);
  if(n==cap)break;
  unsigned j=n++;while(j&&out[j-1].worker>s.worker){out[j]=out[j-1];--j;}out[j]=s;
 }
 return n;
}
template<unsigned S> bool record(const GridIngest::Cache<S>& c,const Snapshot& s,uint16_t index,uint8_t (&out)[RECORD_BYTES]){
 return s.valid&&c.record(s.slot,meta(s),index,out);
}

// Per-worker progress through the current survey. A worker's cursor resets to
// 0 only when it offers a different snapshot (new survey, generation or
// session); a cursor survives the snapshot being retired or evicted, so the
// same survey is never consumed twice. Cursors of absent workers are reused
// only when a new worker needs one.
template<unsigned N> struct Cursors {
 struct Cursor {Snapshot id;uint16_t offset=0;bool used=false;};
 Cursor c[N];
 void clear(){for(auto& x:c)x=Cursor{};}
 // Cursor for this snapshot (reset if the worker moved on), or null when all
 // N cursors belong to workers present in `live`.
 Cursor* at(const Snapshot& s,const Snapshot* live,unsigned n){
  if(!s.valid)return nullptr;
  for(auto& x:c)if(x.used&&x.id.worker==s.worker){if(!same(x.id,s)){x.id=s;x.offset=0;}return &x;}
  Cursor* slot=nullptr;
  for(auto& x:c)if(!x.used){slot=&x;break;}
  if(!slot)for(auto& x:c){
   bool present=false;for(unsigned i=0;i<n;++i)present|=live[i].valid&&live[i].worker==x.id.worker;
   if(!present){slot=&x;break;}
  }
  if(!slot)return nullptr;
  *slot=Cursor{};slot->id=s;slot->used=true;return slot;
 }
 static bool pending(const Cursor* x,const Snapshot& s){return x&&same(x->id,s)&&x->offset<s.count;}
};

// Short labels for UI and serial ("rf stats").
inline const char* coverageName(GridIngest::Coverage c){
 switch(c){case GridIngest::Disabled:return "OFF";case GridIngest::Unmet:return "UNMET";case GridIngest::Missing:return "MISSING";
 case GridIngest::Stale:return "STALE";case GridIngest::Partial:return "PARTIAL";case GridIngest::Fresh:return "FRESH";default:return "?";}
}
inline const char* stateName(GridProfile::State s){
 switch(s){case GridProfile::Offline:return "OFFLINE";case GridProfile::Switching:return "SWITCHING";case GridProfile::Acquiring:return "ACQUIRING";
 case GridProfile::Partial:return "PARTIAL";case GridProfile::Live:return "LIVE";case GridProfile::Stale:return "STALE";default:return "?";}
}
}
