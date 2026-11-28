#include "fg_handshake.h"
#include <string.h>

namespace {
constexpr uint32_t WINDOW_MS = 25000;
constexpr size_t SLOT_COUNT = 16;
struct Exchange {
  uint8_t ap[6], sta[6];
  uint64_t replay12=0, replay34=0;
  uint32_t last=0, first=0;
  uint8_t flags=0;
  bool emitted=false;
};
Exchange slots[SLOT_COUNT] = {};
FGHandshake::Status counts;
FGHandshake::IntelObserver intelObserver=nullptr;
FGHandshake::CaptureScope captureScope=nullptr;
uint8_t pending[6] = {};
bool hasPending=false;
inline uint16_t be16(const uint8_t*p) {return (uint16_t(p[0])<<8)|p[1];}
inline uint64_t be64(const uint8_t*p) {uint64_t n=0;for(int i=0;i<8;++i)n=(n<<8)|p[i];return n;}
bool anyNonzero(const uint8_t*p,size_t n) {for(size_t i=0;i<n;++i)if(p[i])return true;return false;}
struct KeyPacket {uint8_t ap[6], sta[6];uint8_t msg;uint64_t replay;};
bool parse(const uint8_t* f,size_t n,KeyPacket &out) {
  if (!f || n<24 || ((f[0]>>2)&3)!=2 || (f[1]&0x40)) return false;
  const bool toDS=f[1]&1,fromDS=f[1]&2;
  if(toDS==fromDS)return false; // only infrastructure AP/client frames
  const uint8_t sub=f[0]>>4;
  if(sub&4)return false; // null function
  size_t hdr=24;
  if(sub&8)hdr+=2;
  if((f[1]&0x80)&&(sub&8))hdr+=4;
  if(n<hdr+8+4+95)return false;
  const uint8_t* llc=f+hdr;
  const uint8_t snap[8]={0xAA,0xAA,0x03,0,0,0,0x88,0x8E};
  if(memcmp(llc,snap,8))return false;
  const uint8_t* p=llc+8;
  if(p[1]!=3 || be16(p+2)<95 || n<hdr+8+4+be16(p+2))return false;
  const uint8_t* key=p+4;
  if(key[0]!=2 && key[0]!=254)return false; // WPA2 RSN or WPA EAPOL-Key
  const uint16_t ki=be16(key+1);
  if(!(ki&0x0008))return false; // pairwise
  const bool ack=ki&0x0080,mic=ki&0x0100,install=ki&0x0040,secure=ki&0x0200;
  if(ack&&!mic&&!install&&!secure)out.msg=1;
  else if(!ack&&mic&&!install&&!secure)out.msg=2;
  else if(ack&&mic&&install)out.msg=3;
  else if(!ack&&mic&&!install&&secure)out.msg=4;
  else return false;
  // Nonzero MIC for M2/M3/M4, and nonzero nonce for M1/M2/M3.
  if(out.msg!=1 && !anyNonzero(key+77,16))return false;
  if(out.msg!=4 && !anyNonzero(key+13,32))return false;
  out.replay=be64(key+5);
  memcpy(out.ap,f+(toDS?4:10),6);
  memcpy(out.sta,f+(toDS?10:4),6);
  // EAPOL messages M1/M3 AP->STA, M2/M4 STA->AP.
  return (out.msg==1||out.msg==3) ? fromDS : toDS;
}
}
namespace FGHandshake {
void discardIncomplete(){for(auto &s:slots)s={};}
void reset(){for(auto &s:slots)s={};counts={};hasPending=false;}
Status status(){return counts;}
void setIntelObserver(IntelObserver observer){intelObserver=observer;}
void setCaptureScope(CaptureScope scope){captureScope=scope;}
bool captureAllowed(const uint8_t* bytes,size_t len,size_t originalLen){
  KeyPacket p{};
  return captureScope && len==originalLen && parse(bytes,len,p) && captureScope(p.ap);
}
bool takeCompleted(uint8_t ap[6]){
  if(!hasPending || !ap)return false;
  memcpy(ap,pending,6);hasPending=false;return true;
}
void acceptSaved(const uint8_t*bytes,size_t len,size_t originalLen,uint32_t receivedMs){
  // Truncated captures cannot be promoted to a completed exchange.
  if(len!=originalLen || !bytes){++counts.rejected;return;}
  KeyPacket p{};
  if(!parse(bytes,len,p)){++counts.rejected;return;}
  ++counts.eapolKey;
  if(intelObserver)intelObserver(p.ap,1);
  Exchange* slot=nullptr;
  for(auto &s:slots) {
    if(s.flags && uint32_t(receivedMs-s.first)<=WINDOW_MS &&
       !memcmp(s.ap,p.ap,6)&&!memcmp(s.sta,p.sta,6)) {slot=&s;break;}
  }
  if(!slot){
    slot=&slots[0];
    for(auto &s:slots) {
      if(!s.flags || uint32_t(receivedMs-s.first)>WINDOW_MS){slot=&s;break;}
      if(uint32_t(receivedMs-s.last)>uint32_t(receivedMs-slot->last))slot=&s;
    }
    *slot={};slot->first=receivedMs;memcpy(slot->ap,p.ap,6);memcpy(slot->sta,p.sta,6);
  }
  if(slot->flags && uint32_t(receivedMs-slot->first)>WINDOW_MS) {slot->flags=0;slot->emitted=false;slot->first=receivedMs;}
  slot->last=receivedMs;
  // Require M1/M2 share replay counter and M3/M4 share their own.
  switch(p.msg) {
    case 1:
      if(!(slot->flags&1) || slot->replay12!=p.replay) {slot->flags=0;slot->emitted=false;}
      slot->replay12=p.replay;slot->flags|=1;break;
    case 2:
      if(!(slot->flags&1)||p.replay!=slot->replay12) {++counts.partial;return;}
      slot->flags|=2;break;
    case 3:
      if((slot->flags&3)!=3 || p.replay<=slot->replay12) {++counts.partial;return;}
      slot->replay34=p.replay;slot->flags|=4;break;
    case 4:
      if((slot->flags&7)!=7 || p.replay!=slot->replay34) {++counts.partial;return;}
      slot->flags|=8;break;
  }
  // Metadata only: report the highest correlated structural progress in
  // this exchange. The receiver enforces authorization and persistence.
  if(intelObserver){
    uint8_t level=0;
    for(uint8_t i=0;i<4;++i)if(slot->flags&(1U<<i))++level;
    if(level>1)intelObserver(p.ap,level);
  }
  if(slot->flags==15 && !slot->emitted) {
    slot->emitted=true; ++counts.complete;
    // One queued completion; additional completions counted even when HUD busy.
    if(!hasPending){memcpy(pending,p.ap,6);hasPending=true;}
  } else if(slot->flags!=15) ++counts.partial;
}
}
