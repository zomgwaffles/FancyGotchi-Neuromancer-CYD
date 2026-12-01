#pragma once
#include "grid_host_status.h"
constexpr char GRID_RECORD_REQUEST[]="7a3c2a09-cc51-4c50-9a11-706169726564";
constexpr char GRID_RECORD_REPLY[]="7a3c2a0a-cc51-4c50-9a11-706169726564";
constexpr unsigned HOST_RECORD_CAP=128, HOST_RECORD_PAGE=3, HOST_RECORD_BYTES=52;
struct __attribute__((packed)) GridRecordRequest {
 uint8_t magic=0xe3,version=1,role=0,reserved=0;
 uint64_t bridge=0,controller=0,session=0,hostNonce=0,owner=0,survey=0,nonce=0;
 uint16_t offset=0;uint8_t tag[16]={};
};
struct __attribute__((packed)) GridRecordReply {
 uint8_t magic=0xe4,version=1,role=0,reserved=0;
 uint64_t bridge=0,controller=0,session=0,hostNonce=0,owner=0,survey=0,nonce=0;
 uint16_t offset=0,total=0;uint8_t count=0,truncated=0;uint32_t ageMs=0;
 uint8_t data[HOST_RECORD_PAGE][HOST_RECORD_BYTES]={};uint8_t tag[16]={};
};
static_assert(sizeof(GridRecordRequest)==78,"request size");
static_assert(sizeof(GridRecordReply)==242,"reply size");
inline bool gridRecordRequestValid(const GridRecordRequest& q,const GridHostRequest& h,bool ready){
 return q.magic==0xe3&&q.version==1&&!q.reserved&&q.role>=1&&q.role<=3&&q.bridge==h.bridge&&q.controller==h.controller&&q.session==h.session&&q.hostNonce==h.nonce&&q.owner&&q.survey&&q.nonce&&q.offset<=HOST_RECORD_CAP&&h.nonce&&gridHostVerify(q,ready);
}
inline bool gridRecordReplyValid(const GridRecordReply& r,const GridRecordRequest& q,const GridHostSlot& s,bool ready){
 if(r.magic!=0xe4||r.version!=1||r.reserved||r.role!=q.role||r.bridge!=q.bridge||r.controller!=q.controller||r.session!=q.session||r.hostNonce!=q.hostNonce||r.owner!=q.owner||r.survey!=q.survey||r.nonce!=q.nonce||r.offset!=q.offset||r.total!=s.records||r.total>HOST_RECORD_CAP||r.offset>r.total||r.truncated!=s.truncated||r.ageMs>60000||!s.complete||s.owner!=q.owner||s.survey!=q.survey)return false;
 const unsigned remaining=r.total-r.offset;
 return r.count==(remaining<HOST_RECORD_PAGE?remaining:HOST_RECORD_PAGE)&&gridHostVerify(r,ready);
}
