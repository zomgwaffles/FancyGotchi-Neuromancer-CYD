#pragma once
#include <stdint.h>
#include <stddef.h>
#include "grid_scheduler.h"
// P5.2B GRID protocol v2 wire format. Pure layouts and structural validators:
// no radio, key or MAC code here. Callers HMAC-verify the tag (existing
// FG_DUAL_KEY HMAC-SHA256 truncated to 16 bytes, over all bytes before tag)
// before trusting any field. Every v2 message starts with a unique magic and
// version 2, so a v2 tag can never verify as a v1 message or vice versa.
//
// Isolation from v1 (no mixed deployment, no downgrade):
//  - v2 bridge advertises ArrayMsg-compatible bytes with version 2, kind 21.
//    v1 decoders require version 1 / kind 20; v2 decoders require 2 / 21.
//  - v2 uses new characteristic UUIDs; a v1 peer finds none of them.
//  - v2 peers reject any reply whose magic/version is not v2.
// See nodes/PROTOCOL_V2.md.
namespace GridV2 {
using GridScheduler::Role;
using GridScheduler::Profile;
constexpr uint8_t VERSION=2, ADVERT_KIND=21;
constexpr unsigned MAX_WORKERS=GridScheduler::MaxNodes;
constexpr unsigned RECORD_CAP=128, RECORD_PAGE=3, RECORD_BYTES=52;
// Node lease 30 s (P5.2F F7: at 15 s collectors lapsed while the bridge served
// the CYD and the other nodes one connection at a time).
constexpr uint32_t NODE_LEASE_MS=30000, RETAIN_MS=60000;

constexpr char SERVICE[]       ="7a3c2a01-cc51-4c50-9a11-706169726564"; // shared GATT service
constexpr char CHALLENGE[]     ="7a3c2a02-cc51-4c50-9a11-706169726564"; // unchanged layout
constexpr char JOB_REQUEST[]   ="7a3c2a11-cc51-4c50-9a11-706169726564";
constexpr char JOB_REPLY[]     ="7a3c2a12-cc51-4c50-9a11-706169726564";
constexpr char SURVEY_UPLOAD[] ="7a3c2a13-cc51-4c50-9a11-706169726564";
constexpr char SURVEY_ACK[]    ="7a3c2a14-cc51-4c50-9a11-706169726564";
constexpr char HOST_REQUEST[]  ="7a3c2a15-cc51-4c50-9a11-706169726564";
constexpr char HOST_REPLY[]    ="7a3c2a16-cc51-4c50-9a11-706169726564";
constexpr char RECORD_REQUEST[]="7a3c2a17-cc51-4c50-9a11-706169726564";
constexpr char RECORD_REPLY[]  ="7a3c2a18-cc51-4c50-9a11-706169726564";

enum JobStatus : uint8_t { Standby=0, Assigned=1, Guard=2, Full=3, Incompatible=4 };
enum SlotFlag : uint8_t { SlotComplete=1, SlotTruncated=2, SlotAcked=4 };
enum HostFlag : uint8_t { HostGridBle=1, HostSettled=2 };

struct __attribute__((packed)) Advert {
 uint16_t company=0xffff;uint8_t magic=0xd9,version=VERSION,kind=ADVERT_KIND,slot=0;
 uint64_t id=0;uint16_t seq=0,count=0;uint8_t tag[8]={};
};
// Node -> bridge. claimed* report what the node currently runs, so the bridge
// can confirm (ack) a generation/epoch and use the role as a retention hint.
struct __attribute__((packed)) JobRequest {
 uint8_t magic=0xc5,version=VERSION,capabilities=0,claimedRole=0;
 uint64_t bridge=0,node=0,session=0,challenge=0,nonce=0;
 uint32_t claimedGeneration=0,claimedEpoch=0;
 uint8_t tag[16]={};
};
struct __attribute__((packed)) JobReply {
 uint8_t magic=0xc6,version=VERSION,status=0,role=0,profile=0,reserved[3]={};
 uint64_t bridge=0,node=0,session=0,challenge=0,nonce=0;
 uint32_t generation=0,epoch=0,leaseMs=0;
 uint8_t tag[16]={};
};
// Survey pages carry the assignment generation (fence) and the profile epoch
// in force when the scan started (logical-window freshness for the CYD).
struct __attribute__((packed)) SurveyUpload {
 uint8_t magic=0xd5,version=VERSION,role=0,count=0,truncated=0,reserved=0;
 uint64_t node=0,session=0,jobNonce=0,survey=0,nonce=0;
 uint32_t generation=0,epoch=0,scanMs=0;
 uint16_t total=0,offset=0,filtered=0;
 uint8_t data[RECORD_PAGE][RECORD_BYTES]={};
 uint8_t tag[16]={};
};
struct __attribute__((packed)) SurveyAck {
 uint8_t magic=0xd6,version=VERSION,role=0,complete=0;
 uint64_t node=0,session=0,jobNonce=0,survey=0,nonce=0;
 uint32_t generation=0;
 uint16_t total=0,next=0;
 uint8_t tag[16]={};
};
// CYD -> bridge. Every authenticated status poll also refreshes the desired
// profile; the bridge falls back to IDLE if refreshes stop.
struct __attribute__((packed)) HostRequest {
 uint8_t magic=0xe5,version=VERSION,profile=0,flags=0;
 uint64_t bridge=0,controller=0,session=0,challenge=0,nonce=0;
 uint8_t tag[16]={};
};
struct __attribute__((packed)) WorkerSlot {
 uint64_t worker=0,survey=0;
 uint32_t generation=0,surveyEpoch=0,ageMs=0;
 uint16_t records=0;
 uint8_t role=0,capabilities=0,flags=0,reserved=0;
};
// Read with a GATT long read (> one ATT PDU at MTU 247); single active
// connection and value set per request, so the blob reads are coherent.
struct __attribute__((packed)) HostReply {
 uint8_t magic=0xe6,version=VERSION,guard=0,desiredProfile=0,effectiveProfile=0,flags=0,workerCount=0,unmetMask=0;
 uint64_t bridge=0,controller=0,session=0,challenge=0,nonce=0;
 uint32_t epoch=0;
 WorkerSlot workers[MAX_WORKERS]={};
 uint8_t tag[16]={};
};
struct __attribute__((packed)) RecordRequest {
 uint8_t magic=0xe7,version=VERSION,reserved[2]={};
 uint64_t bridge=0,controller=0,session=0,hostNonce=0,worker=0,survey=0,nonce=0;
 uint32_t generation=0;uint16_t offset=0;
 uint8_t tag[16]={};
};
struct __attribute__((packed)) RecordReply {
 uint8_t magic=0xe8,version=VERSION,role=0,count=0,truncated=0;
 uint64_t bridge=0,controller=0,session=0,hostNonce=0,worker=0,survey=0,nonce=0;
 uint32_t generation=0,ageMs=0;uint16_t offset=0,total=0;
 uint8_t data[RECORD_PAGE][RECORD_BYTES]={};
 uint8_t tag[16]={};
};
static_assert(sizeof(Advert)==26,"advert layout");
static_assert(sizeof(JobRequest)==68,"job request layout");
static_assert(sizeof(JobReply)==76,"job reply layout");
static_assert(sizeof(SurveyUpload)==236&&sizeof(SurveyUpload)<=244,"upload fits one ATT write at MTU 247");
static_assert(sizeof(SurveyAck)==68,"ack layout");
static_assert(sizeof(HostRequest)==60,"host request layout");
static_assert(sizeof(WorkerSlot)==34,"worker slot layout");
static_assert(sizeof(HostReply)==272&&sizeof(HostReply)<=512,"host reply fits GATT attribute");
static_assert(sizeof(RecordRequest)==82,"record request layout");
static_assert(sizeof(RecordReply)==245&&sizeof(RecordReply)<=246,"record page fits one ATT read at MTU 247");

inline bool roleOk(uint8_t r){return r<=GridScheduler::Ble;}
inline bool capsOk(uint8_t c){return c&&!(c&~GridScheduler::All);}
inline bool profileOk(uint8_t p){return p<=GridScheduler::GhostSignal;}
inline bool allowed(uint8_t caps,uint8_t role){return role==GridScheduler::Standby||(caps&GridScheduler::roleBit(Role(role)));}
template<size_t N> inline bool zero(const uint8_t (&b)[N]){uint8_t x=0;for(auto v:b)x|=v;return !x;}

inline bool advertValid(const Advert& a){return a.company==0xffff&&a.magic==0xd9&&a.version==VERSION&&a.kind==ADVERT_KIND&&!a.slot&&a.id&&a.seq;}
// Bridge side, after MAC verification. challenge==0 means already consumed.
inline bool jobRequestValid(const JobRequest& q,uint64_t bridge,uint64_t session,uint64_t challenge){
 return q.magic==0xc5&&q.version==VERSION&&bridge&&q.bridge==bridge&&q.node&&q.node!=bridge&&session&&q.session==session&&challenge&&q.challenge==challenge&&q.nonce&&roleOk(q.claimedRole)&&!(q.capabilities&~GridScheduler::All);
}
// Node side, after MAC verification.
inline bool jobReplyValid(const JobReply& r,const JobRequest& q){
 if(r.magic!=0xc6||r.version!=VERSION||!zero(r.reserved)||r.bridge!=q.bridge||r.node!=q.node||r.session!=q.session||r.challenge!=q.challenge||r.nonce!=q.nonce||!roleOk(r.role)||!profileOk(r.profile))return false;
 switch(r.status){
 case Assigned:return r.role!=GridScheduler::Standby&&allowed(q.capabilities,r.role)&&r.generation&&r.epoch&&r.leaseMs==NODE_LEASE_MS;
 case Standby:return r.role==GridScheduler::Standby&&r.generation&&r.epoch&&!r.leaseMs;
 case Guard:case Full:case Incompatible:return r.role==GridScheduler::Standby&&!r.generation&&!r.leaseMs;
 default:return false;
 }
}
inline bool uploadValid(const SurveyUpload& p){
 const unsigned remaining=p.offset<=p.total?p.total-p.offset:0;
 return p.magic==0xd5&&p.version==VERSION&&!p.reserved&&p.role>=GridScheduler::Wifi2G&&p.role<=GridScheduler::Ble&&p.node&&p.session&&p.jobNonce&&p.survey&&p.nonce&&p.generation&&p.epoch&&p.total<=RECORD_CAP&&p.offset<=p.total&&p.count==(remaining<RECORD_PAGE?remaining:RECORD_PAGE)&&p.truncated<=1&&(p.role==GridScheduler::Ble||!p.filtered);
}
inline bool ackValid(const SurveyAck& a,const SurveyUpload& p){
 return a.magic==0xd6&&a.version==VERSION&&a.role==p.role&&a.node==p.node&&a.session==p.session&&a.jobNonce==p.jobNonce&&a.survey==p.survey&&a.nonce==p.nonce&&a.generation==p.generation&&a.total==p.total&&a.next<=a.total&&a.complete<=1&&(bool)a.complete==(a.next==a.total);
}
inline bool hostRequestValid(const HostRequest& q,uint64_t bridge,uint64_t session,uint64_t challenge){
 return q.magic==0xe5&&q.version==VERSION&&bridge&&q.bridge==bridge&&q.controller&&q.controller!=bridge&&session&&q.session==session&&challenge&&q.challenge==challenge&&q.nonce&&profileOk(q.profile)&&!(q.flags&~HostGridBle);
}
// CYD side, after MAC verification. Workers are packed first, sorted by id.
inline bool hostReplyValid(const HostReply& r,const HostRequest& q){
 if(r.magic!=0xe6||r.version!=VERSION||r.guard>1||r.bridge!=q.bridge||r.controller!=q.controller||r.session!=q.session||r.challenge!=q.challenge||r.nonce!=q.nonce)return false;
 if(!profileOk(r.desiredProfile)||!profileOk(r.effectiveProfile)||(r.flags&~(HostGridBle|HostSettled))||r.workerCount>MAX_WORKERS||(r.unmetMask&~GridScheduler::All)||!r.epoch)return false;
 if(r.guard&&(r.workerCount||(r.flags&HostSettled)))return false;
 for(unsigned i=0;i<MAX_WORKERS;++i){
  const auto& s=r.workers[i];
  if(i>=r.workerCount){if(s.worker||s.survey||s.generation||s.surveyEpoch||s.ageMs||s.records||s.role||s.capabilities||s.flags||s.reserved)return false;continue;}
  if(!s.worker||(i&&s.worker<=r.workers[i-1].worker)||!s.generation||!roleOk(s.role)||!capsOk(s.capabilities)||!allowed(s.capabilities,s.role)||s.reserved||(s.flags&~(SlotComplete|SlotTruncated|SlotAcked)))return false;
  if(s.flags&SlotComplete){if(s.role==GridScheduler::Standby||!s.survey||!s.surveyEpoch||s.ageMs>RETAIN_MS||s.records>RECORD_CAP)return false;}
  else if(s.survey||s.surveyEpoch||s.ageMs||s.records||(s.flags&SlotTruncated))return false;
 }
 return true;
}
inline bool recordRequestValid(const RecordRequest& q,const HostRequest& h){
 return q.magic==0xe7&&q.version==VERSION&&zero(q.reserved)&&q.bridge==h.bridge&&q.controller==h.controller&&q.session==h.session&&h.nonce&&q.hostNonce==h.nonce&&q.worker&&q.survey&&q.nonce&&q.generation&&q.offset<=RECORD_CAP;
}
inline bool recordReplyValid(const RecordReply& r,const RecordRequest& q,const WorkerSlot& s){
 if(r.magic!=0xe8||r.version!=VERSION||r.role!=s.role||r.bridge!=q.bridge||r.controller!=q.controller||r.session!=q.session||r.hostNonce!=q.hostNonce||r.worker!=q.worker||r.survey!=q.survey||r.nonce!=q.nonce||r.generation!=q.generation||r.offset!=q.offset)return false;
 if(!(s.flags&SlotComplete)||s.worker!=q.worker||s.survey!=q.survey||s.generation!=q.generation||r.total!=s.records||r.offset>r.total||r.truncated!=((s.flags&SlotTruncated)?1:0)||r.ageMs>RETAIN_MS)return false;
 const unsigned remaining=r.total-r.offset;
 return r.count==(remaining<RECORD_PAGE?remaining:RECORD_PAGE);
}
}
