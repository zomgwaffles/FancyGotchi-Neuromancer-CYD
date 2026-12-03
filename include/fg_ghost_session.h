#pragma once
#include "fg_ghost_history.h"
#include "fg_ghost_enroll.h"
#include "fg_ghost_view.h"
#include "grid_cyd_records.h"
// P5.2F F5: watched-device history over one merged round of every fresh BLE
// source (design note in nodes/P52F_MIGRATION_PLAN.md, D4).
namespace FGGhostSession {
using Key=FGGhostEnroll::Key;
using Snapshot=GridCydRecords::Snapshot;
using Device=FGGhostHistory::Device;
enum Kind : uint8_t { First=1, Missed=2, Returned=3 };
struct Event { uint32_t at=0; uint8_t slot=0,kind=0; };
constexpr unsigned Sources=3;
constexpr uint32_t SourceFreshMs=GridProfile::FRESH_MS; // same rule as the cache's fresh flag
// Source signature of one merged round.
struct Round {
 struct Id {uint64_t worker=0,survey=0;uint32_t generation=0;};
 uint64_t bridge=0,session=0;Id ids[Sources];unsigned n=0;bool truncated=false;
 bool has(const Snapshot& s)const{for(unsigned i=0;i<n;++i)if(ids[i].worker==s.worker&&ids[i].generation==s.generation&&ids[i].survey==s.survey)return true;return false;}
};
inline bool usable(const Snapshot& s){
 return s.valid&&s.role==GridScheduler::Ble&&s.ageMs<=SourceFreshMs&&s.count<=128&&s.bridge&&s.session&&s.worker&&s.survey;
}
// Usable sources of one bridge session (the first usable one's), at most
// Sources, into out[]; returns how many.
inline unsigned select(const Snapshot* list,unsigned n,Snapshot (&out)[Sources]){
 unsigned m=0;
 for(unsigned i=0;i<n&&m<Sources;++i){
  if(!usable(list[i]))continue;
  if(m&&(list[i].bridge!=out[0].bridge||list[i].session!=out[0].session))continue;
  out[m++]=list[i];
 }
 return m;
}
inline Round signature(const Snapshot* s,unsigned n){
 Round r;if(!n)return r;r.bridge=s[0].bridge;r.session=s[0].session;
 for(unsigned i=0;i<n&&i<Sources;++i){r.ids[i].worker=s[i].worker;r.ids[i].survey=s[i].survey;r.ids[i].generation=s[i].generation;r.truncated|=s[i].truncated;++r.n;}
 return r;
}
class Session {
 public:
 static constexpr size_t Capacity=FGGhostEnroll::Capacity, EventCapacity=24;
 size_t count()const{return count_;}
 size_t eventCount()const{return eventCount_;}
 const Event& event(size_t i)const{return events_[(head_+EventCapacity-1-i)%EventCapacity];}
 const Device& device(size_t i)const{return history_.at(i);}
 const Key& key(size_t i)const{return keys_[i];}
 int index(const Key& k)const{return FGGhostEnroll::index(keys_,count_,k);}
 bool fresh()const{return fresh_;}
 bool partial()const{return last_.truncated;}
 unsigned sources()const{return last_.n;}
 const char* presence(size_t i)const{
  if(i>=count_||!fresh_)return "UNKNOWN";
  const auto& d=device(i);
  if(observed_&(1u<<i))return "SEEN";
  if(last_.truncated)return "PARTIAL";
  if(!d.seen)return "NOT YET SEEN";
  return d.present?"MISSED 1":"NOT SEEN";
 }
 void reset(){count_=0;configured_=false;last_=Round{};gap_=false;clearHistory();}
 // Enroll only stable authorized keys; never backfill pre-enrollment cached data:
 // the sources current at enrollment become the baseline round.
 bool configure(const Key* list,size_t n,const Snapshot* baseline,unsigned bn){
  if(n>Capacity||(n&&!list)){reset();return false;}
  Key next[Capacity]{};size_t total=0;
  for(size_t i=0;i<n;++i)if(FGGhostEnroll::eligible(list[i]))FGArrayCount::insert(next,Capacity,total,list[i]);
  bool same=configured_&&total==count_;
  for(size_t i=0;i<total&&same;++i)same=!memcmp(next[i].bytes,keys_[i].bytes,7);
  if(same)return false;
  memcpy(keys_,next,total*sizeof(Key));count_=total;configured_=true;
  Snapshot use[Sources];const unsigned m=baseline?select(baseline,bn,use):0;
  clearHistory();last_=signature(use,m);gap_=false;return true;
 }
 void unavailable(){if(fresh_)gap_=true;fresh_=false;}
 // True when the usable sources include a survey not in the last round.
 bool pending(const Snapshot* list,unsigned n)const{
  if(!configured_||!count_||!list)return false;
  Snapshot use[Sources];const unsigned m=select(list,n,use);
  if(!m)return false;
  if(!last_.n||last_.bridge!=use[0].bridge||last_.session!=use[0].session)return true;
  for(unsigned i=0;i<m;++i)if(!last_.has(use[i]))return true;
  return false;
 }
 // read(source,index,raw) copies one exact record; verify(source) confirms the
 // source is still current. Read/verify failure: nothing committed, retried
 // next poll (no gap). Undecodable record: unavailable (gap).
 template<class Reader,class Verify> uint8_t ingest(const Snapshot* list,unsigned n,uint32_t now,Reader read,Verify verify){
  if(!pending(list,n))return 0;
  Snapshot use[Sources];const unsigned m=select(list,n,use);
  FGGhostHistory::Record found[Capacity]{};uint16_t mask=0;
  for(unsigned s=0;s<m;++s)for(uint16_t j=0;j<use[s].count;++j){
   uint8_t raw[GridCydRecords::RECORD_BYTES];FGGhostView::Record r;
   if(!read(use[s],j,raw))return 0;
   if(!FGGhostView::decode(raw,r)){unavailable();return 0;}
   Key k{};memcpy(k.bytes,r.address,6);k.bytes[6]=r.type;
   const int i=index(k);if(i<0)continue;
   auto& v=found[i];if((mask&(1u<<i))&&v.rssi>=r.rssi)continue;
   memcpy(v.address,r.address,6);v.addressType=r.type;v.rssi=r.rssi;v.flags=r.flags;v.manufacturer=r.company;
   memcpy(v.name,r.name,sizeof(v.name));memcpy(v.service,r.service,sizeof(v.service));mask|=1u<<i;
  }
  for(unsigned s=0;s<m;++s)if(!verify(use[s]))return 0;
  const Round r=signature(use,m);
  if(gap_||(last_.n&&(last_.bridge!=r.bridge||last_.session!=r.session)))clearHistory();
  uint16_t seen=0,present=0;
  for(size_t i=0;i<count_;++i){if(device(i).seen)seen|=1u<<i;if(device(i).present)present|=1u<<i;}
  size_t k=0;for(size_t i=0;i<count_;++i)if(mask&(1u<<i)){if(k!=i)found[k]=found[i];++k;}
  if(!++round_)++round_;
  if(!history_.ingest(1,round_,found,k,r.truncated,now)){unavailable();return 0;}
  last_=r;fresh_=true;gap_=false;observed_=mask;
  uint8_t noteworthy=0;
  for(size_t i=0;i<count_;++i){const auto& d=device(i);uint8_t kind=0;
   if(d.reappeared)kind=Returned;
   else if(d.seen&&!(seen&(1u<<i)))kind=First;
   else if(!d.present&&(present&(1u<<i))&&!r.truncated)kind=Missed;
   if(kind){auto& e=events_[head_];e.at=now;e.slot=(uint8_t)i;e.kind=kind;head_=(head_+1)%EventCapacity;if(eventCount_<EventCapacity)++eventCount_;if(kind>noteworthy)noteworthy=kind;}
  }
  return noteworthy;
 }
 private:
 FGGhostHistory::History history_{};Key keys_[Capacity]{};size_t count_=0;
 Event events_[EventCapacity]{};size_t head_=0,eventCount_=0;
 Round last_{};uint64_t round_=0;uint16_t observed_=0;bool configured_=false,fresh_=false,gap_=false;
 void clearHistory(){history_=FGGhostHistory::History{};for(size_t i=0;i<count_;++i)history_.enroll(keys_[i].bytes,keys_[i].bytes[6]);head_=eventCount_=0;observed_=0;fresh_=false;}
};
}
