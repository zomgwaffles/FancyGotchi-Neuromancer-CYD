#pragma once
#include "fg_ghost_history.h"
#include "fg_ghost_enroll.h"
#include "fg_ghost_view.h"
namespace FGGhostSession {
using Key=FGGhostEnroll::Key;
using Snapshot=FGArrayRecords::Snapshot;
using Device=FGGhostHistory::Device;
enum Kind : uint8_t { First=1, Missed=2, Returned=3 };
struct Event { uint32_t at=0; uint8_t slot=0,kind=0; };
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
 const char* presence(size_t i)const{
  if(i>=count_||!fresh_)return "UNKNOWN";
  const auto& d=device(i);
  if(observed_&(1u<<i))return "SEEN";
  if(last_.truncated)return "PARTIAL";
  if(!d.seen)return "NOT YET SEEN";
  return d.present?"MISSED 1":"NOT SEEN";
 }
 void reset(){count_=0;configured_=false;last_=Snapshot{};gap_=false;clearHistory();}
 // Enroll only stable authorized keys; never backfill pre-enrollment cached data.
 bool configure(const Key* list,size_t n,const Snapshot& baseline){
  if(n>Capacity||(n&&!list)){reset();return false;}
  Key next[Capacity]{};size_t total=0;
  for(size_t i=0;i<n;++i)if(FGGhostEnroll::eligible(list[i]))FGArrayCount::insert(next,Capacity,total,list[i]);
  bool same=configured_&&total==count_;
  for(size_t i=0;i<total&&same;++i)same=!memcmp(next[i].bytes,keys_[i].bytes,7);
  if(same)return false;
  memcpy(keys_,next,total*sizeof(Key));count_=total;configured_=true;
  clearHistory();last_=baseline;gap_=false;return true;
 }
 void unavailable(){if(fresh_)gap_=true;fresh_=false;}
 bool pending(const Snapshot& s)const{
  return configured_&&count_&&s.valid&&s.ageMs<=60000&&s.count<=128&&s.bridge&&s.session&&s.owner&&s.survey&&(!last_.valid||!FGArrayCount::same(last_,s));
 }
 // Reader returns exact snapshot records; verifier confirms same snapshot still current.
 // Only enrolled matches retained. No partial commit even on mid-read failure.
 template<class Reader,class Verify> uint8_t ingest(const Snapshot& s,uint32_t now,Reader read,Verify verify){
  if(!pending(s))return 0;
  FGGhostHistory::Record found[Capacity]{};uint16_t mask=0;
  for(uint16_t j=0;j<s.count;++j){
   uint8_t raw[FGArrayRecords::RecordBytes];FGGhostView::Record r;
   if(!read(j,raw)||!FGGhostView::decode(raw,r)){unavailable();return 0;}
   Key k{};memcpy(k.bytes,r.address,6);k.bytes[6]=r.type;
   const int i=index(k);if(i<0)continue;
   auto& v=found[i];if((mask&(1u<<i))&&v.rssi>=r.rssi)continue;
   memcpy(v.address,r.address,6);v.addressType=r.type;v.rssi=r.rssi;v.flags=r.flags;v.manufacturer=r.company;
   memcpy(v.name,r.name,sizeof(v.name));memcpy(v.service,r.service,sizeof(v.service));mask|=1u<<i;
  }
  if(!verify()){unavailable();return 0;}
  if(gap_||(last_.valid&&(last_.bridge!=s.bridge||last_.session!=s.session||last_.owner!=s.owner)))clearHistory();
  uint16_t seen=0,present=0;
  for(size_t i=0;i<count_;++i){if(device(i).seen)seen|=1u<<i;if(device(i).present)present|=1u<<i;}
  size_t n=0;for(size_t i=0;i<count_;++i)if(mask&(1u<<i)){if(n!=i)found[n]=found[i];++n;}
  if(!history_.ingest(s.owner,s.survey,found,n,s.truncated,now)){unavailable();return 0;}
  last_=s;fresh_=true;gap_=false;observed_=mask;
  uint8_t noteworthy=0;
  for(size_t i=0;i<count_;++i){const auto& d=device(i);uint8_t kind=0;
   if(d.reappeared)kind=Returned;
   else if(d.seen&&!(seen&(1u<<i)))kind=First;
   else if(!d.present&&(present&(1u<<i))&&!s.truncated)kind=Missed;
   if(kind){auto& e=events_[head_];e.at=now;e.slot=(uint8_t)i;e.kind=kind;head_=(head_+1)%EventCapacity;if(eventCount_<EventCapacity)++eventCount_;if(kind>noteworthy)noteworthy=kind;}
  }
  return noteworthy;
 }
 private:
 FGGhostHistory::History history_{};Key keys_[Capacity]{};size_t count_=0;
 Event events_[EventCapacity]{};size_t head_=0,eventCount_=0;
 Snapshot last_{};uint16_t observed_=0;bool configured_=false,fresh_=false,gap_=false;
 void clearHistory(){history_=FGGhostHistory::History{};for(size_t i=0;i<count_;++i)history_.enroll(keys_[i].bytes,keys_[i].bytes[6]);head_=eventCount_=0;observed_=0;fresh_=false;}
};
}
