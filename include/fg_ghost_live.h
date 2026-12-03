#pragma once
#include "fg_ghost_session.h"
// P5.2F F5: GHOST LIVE list as a deduplicated union of the fresh BLE sources
// (address + type, strongest RSSI). Pure and bounded: rows hold only the key,
// RSSI and where the strongest copy lives; the record itself is re-read by
// (source, index) with the facade's identity check.
namespace FGGhostLive {
using Snapshot=GridCydRecords::Snapshot;
using FGGhostSession::Sources;
constexpr unsigned Capacity=128;
struct Row {uint8_t key[7];int8_t rssi;uint8_t source,index;};
class Union {
 public:
 Snapshot src[Sources];unsigned sources=0;
 Row rows[Capacity];uint16_t count=0;
 uint32_t ageMs=0; // newest source age when built
 bool valid=false,truncated=false,overflow=false;
 void clear(){sources=0;count=0;ageMs=0;valid=truncated=overflow=false;}
 bool partial()const{return truncated||overflow;}
 // Same bridge session as these sources (detail view stays open across surveys).
 bool sameSession(const Snapshot* use,unsigned n)const{return valid&&n&&sources&&src[0].bridge==use[0].bridge&&src[0].session==use[0].session;}
 // Same source set and surveys: no rebuild needed.
 bool same(const Snapshot* use,unsigned n)const{
  if(!valid||n!=sources)return false;
  for(unsigned i=0;i<n;++i)if(!GridCydRecords::same(src[i],use[i]))return false;
  return true;
 }
 // use[] from FGGhostSession::select. read(source,index,raw). False leaves the
 // union invalid (caller retries next frame).
 template<class Reader> bool build(const Snapshot* use,unsigned n,Reader read){
  clear();if(!n||n>Sources)return false;
  for(unsigned s=0;s<n;++s){
   src[s]=use[s];truncated|=use[s].truncated;
   if(!s||use[s].ageMs<ageMs)ageMs=use[s].ageMs;
   for(uint16_t j=0;j<use[s].count&&j<128;++j){
    uint8_t raw[GridCydRecords::RECORD_BYTES];
    if(!read(use[s],j,raw)){clear();return false;}
    const int8_t rssi=(int8_t)raw[7];
    unsigned i=0;while(i<count&&memcmp(rows[i].key,raw,7))++i;
    if(i<count){if(rssi>rows[i].rssi){rows[i].rssi=rssi;rows[i].source=uint8_t(s);rows[i].index=uint8_t(j);}continue;}
    if(count==Capacity){overflow=true;continue;}
    Row& r=rows[count++];memcpy(r.key,raw,7);r.rssi=rssi;r.source=uint8_t(s);r.index=uint8_t(j);
   }
  }
  sources=n;valid=true;return true;
 }
 template<class Reader> bool row(uint16_t i,Reader read,uint8_t (&raw)[GridCydRecords::RECORD_BYTES])const{
  if(!valid||i>=count)return false;
  const Row& r=rows[i];
  return read(src[r.source],r.index,raw)&&!memcmp(raw,r.key,7);
 }
};
}
