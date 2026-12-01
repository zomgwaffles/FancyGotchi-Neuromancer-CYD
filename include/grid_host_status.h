#pragma once
#include <stdint.h>
#include <stddef.h>
#include <cstring>
#include <mbedtls/md.h>
// Include after the local pairing-key protocol header. No key material here.
constexpr char GRID_HOST_SERVICE[]="7a3c2a01-cc51-4c50-9a11-706169726564";
constexpr char GRID_HOST_CHALLENGE[]="7a3c2a02-cc51-4c50-9a11-706169726564";
constexpr char GRID_HOST_REQUEST[]="7a3c2a07-cc51-4c50-9a11-706169726564";
constexpr char GRID_HOST_REPLY[]="7a3c2a08-cc51-4c50-9a11-706169726564";
struct __attribute__((packed)) GridHostAdvert {
 uint16_t company=0xffff;uint8_t magic=0xd9,version=1,kind=20,slot=0;
 uint64_t id=0;uint16_t seq=0,count=0;uint8_t tag[8]={};
};
struct __attribute__((packed)) GridHostChallenge {uint64_t session=0,challenge=0;};
struct __attribute__((packed)) GridHostRequest {
 uint8_t magic=0xe1,version=1;
 uint64_t bridge=0,controller=0,session=0,challenge=0,nonce=0;
 uint8_t tag[16]={};
};
struct __attribute__((packed)) GridHostSlot {
 uint64_t owner=0,survey=0;uint32_t ageMs=0;uint16_t records=0;
 uint8_t complete=0,truncated=0;
};
struct __attribute__((packed)) GridHostReply {
 uint8_t magic=0xe2,version=1,guard=0,reserved=0;
 uint64_t bridge=0,controller=0,session=0,challenge=0,nonce=0;
 GridHostSlot slots[3]={};uint8_t tag[16]={};
};
static_assert(sizeof(GridHostAdvert)==26,"advert layout");
static_assert(sizeof(GridHostRequest)==58,"host request layout");
static_assert(sizeof(GridHostReply)==132,"host reply layout");
template<class T> inline bool gridHostMac(const T& p,bool ready,uint8_t* digest){
 if(!ready)return false;
 const auto* md=mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
 return md&&mbedtls_md_hmac(md,FG_DUAL_KEY,sizeof(FG_DUAL_KEY),reinterpret_cast<const uint8_t*>(&p),offsetof(T,tag),digest)==0;
}
template<class T> inline bool gridHostSign(T& p,bool ready){uint8_t d[32];if(!gridHostMac(p,ready,d))return false;memcpy(p.tag,d,sizeof(p.tag));return true;}
template<class T> inline bool gridHostVerify(const T& p,bool ready){uint8_t d[32];if(!gridHostMac(p,ready,d))return false;uint8_t diff=0;for(unsigned i=0;i<sizeof(p.tag);++i)diff|=p.tag[i]^d[i];return !diff;}
inline bool gridHostAdvertValid(const GridHostAdvert& a,bool ready){return a.company==0xffff&&a.magic==0xd9&&a.version==1&&a.kind==20&&a.slot==0&&a.id&&a.seq&&gridHostVerify(a,ready);}
inline bool gridHostReplyValid(const GridHostReply& r,const GridHostRequest& q,bool ready){
 if(r.magic!=0xe2||r.version!=1||r.guard>1||r.reserved||r.bridge!=q.bridge||r.controller!=q.controller||r.session!=q.session||r.challenge!=q.challenge||r.nonce!=q.nonce||!gridHostVerify(r,ready))return false;
 for(unsigned i=0;i<3;++i){const auto& s=r.slots[i];if(s.complete>1||s.truncated>1||s.records>128)return false;
  if(s.complete){if(!s.owner||!s.survey||s.ageMs>60000)return false;}
  else if(s.survey||s.ageMs||s.records||s.truncated)return false;
  if(r.guard&&s.owner)return false;
  for(unsigned j=0;j<i;++j)if(s.owner&&s.owner==r.slots[j].owner)return false;
 }
 return true;
}
