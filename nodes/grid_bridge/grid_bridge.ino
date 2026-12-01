// GRID_BRIDGE: phase 3, authenticated jobs and survey upload.
#include "survey_upload.h"
#include "grid_host_status.h"
#include "grid_host_records.h"
using namespace GridJobs;
static Registry registry;
static uint64_t bridgeId=0,session=0;
static uint32_t bootMs=0;
static bool running=false,guard=true;
static NimBLECharacteristic *challengeChar=nullptr,*replyChar=nullptr;
static uint16_t activeHandle=0xffff;
static uint64_t challenge=0;
static NimBLECharacteristic* ackChar=nullptr;
static NimBLECharacteristic* hostReplyChar=nullptr;
static NimBLECharacteristic* recordReplyChar=nullptr;
static GridHostRequest hostAuth;
static uint32_t hostAuthAt=0;
static uint64_t authNode=0,authNonce=0;
static uint8_t authRole=STANDBY;
static uint32_t authUntil=0;
struct SurveyState {
 uint64_t owner=0,survey=0;
 uint16_t total=0,next=0,filtered=0;
 uint32_t scanMs=0,completedAt=0;
 uint8_t truncated=0;
 bool complete=false;
 uint8_t data[GRID_CAP][GRID_RECORD_BYTES]={};
};
// Accessed only by serialized GATT callbacks. Latest snapshot per job, volatile.
static SurveyState surveys[3];
static void clearAuth(){authNode=0;authNonce=0;authRole=STANDBY;authUntil=0;}
static portMUX_TYPE registryMux=portMUX_INITIALIZER_UNLOCKED;
class BridgeServer:public NimBLEServerCallbacks {
 void onConnect(NimBLEServer* s,NimBLEConnInfo& info) override {
  if(activeHandle!=0xffff){s->disconnect(info.getConnHandle());return;}
  activeHandle=info.getConnHandle();challenge=jobRandom();clearAuth();hostAuth=GridHostRequest{};hostAuthAt=0;
  JobChallenge c;c.session=session;c.challenge=challenge;
  challengeChar->setValue((const uint8_t*)&c,sizeof(c));
  const uint8_t invalid=0;replyChar->setValue(&invalid,1);ackChar->setValue(&invalid,1);hostReplyChar->setValue(&invalid,1);recordReplyChar->setValue(&invalid,1);
 }
 void onDisconnect(NimBLEServer*,NimBLEConnInfo& info,int) override {
  if(info.getConnHandle()!=activeHandle)return;
  activeHandle=0xffff;challenge=0;clearAuth();hostAuth=GridHostRequest{};hostAuthAt=0;
 }
} serverCallbacks;
class JobHandler:public NimBLECharacteristicCallbacks {
 void onWrite(NimBLECharacteristic* c,NimBLEConnInfo& info) override {
  if(info.getConnHandle()!=activeHandle)return;
  const uint8_t invalid=0;replyChar->setValue(&invalid,1);
  const auto bytes=c->getValue();JobRequest req;
  if(bytes.size()!=sizeof(req))return;
  memcpy(&req,bytes.data(),sizeof(req));
  if(req.magic!=0xc1||req.version!=1||req.bridge!=bridgeId||!req.node||req.node==bridgeId||
     req.session!=session||!challenge||req.challenge!=challenge||!req.nonce||!dualSurveyVerify(req)){
   Serial.println("[BRIDGE] REJECT job request");return;
  }
  challenge=0; // One signed request per connection challenge.
  JobReply r;r.bridge=bridgeId;r.node=req.node;r.session=session;r.challenge=req.challenge;r.nonce=req.nonce;
  const uint32_t now=millis();
  portENTER_CRITICAL(&registryMux);
  if(guard&&(uint32_t)(now-bootMs)>=BRIDGE_HOLD_MS)guard=false;
  if(guard)r.status=2;
  else {r.role=registry.request(req.node,now);r.status=r.role?1:0;r.leaseMs=r.role?NODE_LEASE_MS:0;}
  portEXIT_CRITICAL(&registryMux);
  if(!dualSurveySign(r))return;
  if(r.status==1){authNode=req.node;authNonce=req.nonce;authRole=r.role;authUntil=now+NODE_LEASE_MS;}
  replyChar->setValue((const uint8_t*)&r,sizeof(r));
  Serial.printf("[BRIDGE] JOB node=%016llX role=%s status=%u lease_ms=%lu\n",(unsigned long long)req.node, name(r.role),r.status,(unsigned long)r.leaseMs);
 }
} jobHandler;
class SurveyHandler:public NimBLECharacteristicCallbacks {
 void onWrite(NimBLECharacteristic* c,NimBLEConnInfo& info) override {
  if(info.getConnHandle()!=activeHandle)return;
  const uint8_t invalid=0;ackChar->setValue(&invalid,1);
  SurveyUpload p;const auto bytes=c->getValue();
  if(bytes.size()!=sizeof(p))return;
  memcpy(&p,bytes.data(),sizeof(p));
  if(p.magic!=0xd1||p.version!=1||!authNode||p.node!=authNode||p.session!=session||
     p.jobNonce!=authNonce||p.role!=authRole||p.role<WIFI_2G||p.role>BLE_SCAN||
     due(millis(),authUntil)||!p.survey||!p.nonce||p.total>GRID_CAP||p.offset>p.total||
     p.count!=min((unsigned)GRID_PAGE,(unsigned)(p.total-p.offset))||p.truncated>1||
     (p.role!=BLE_SCAN&&p.filtered)||!dualSurveyVerify(p))return;
  for(unsigned i=0;i<p.count;++i)if(!gridRecordValid(p.role,p.data[i]))return;
  auto& s=surveys[p.role-1];
  if(s.owner!=p.node||s.survey!=p.survey){
   if(p.offset==0){
    s.owner=p.node;s.survey=p.survey;s.total=p.total;s.next=0;s.filtered=p.filtered;
    s.scanMs=p.scanMs;s.truncated=p.truncated;s.complete=false;
   }else{
    // The bridge lost its partial state, e.g. after reboot. Ask for restart.
    SurveyAck a;a.role=p.role;a.node=p.node;a.session=session;a.jobNonce=p.jobNonce;
    a.survey=p.survey;a.nonce=p.nonce;a.total=p.total;
    if(dualSurveySign(a))ackChar->setValue((const uint8_t*)&a,sizeof(a));
    return;
   }
  }
  if(s.total!=p.total||s.filtered!=p.filtered||s.scanMs!=p.scanMs||s.truncated!=p.truncated)return;
  if(!s.complete&&p.offset==s.next){
   for(unsigned i=0;i<p.count;++i)memcpy(s.data[s.next+i],p.data[i],GRID_RECORD_BYTES);
   s.next+=p.count;
   if(s.next==s.total){
    s.complete=true;s.completedAt=millis();
    Serial.printf("[BRIDGE] SURVEY COMPLETE node=%016llX role=%s survey=%016llX records=%u filtered=%u truncated=%u scan_ms=%lu\n",
     (unsigned long long)p.node,name(p.role),(unsigned long long)p.survey,s.total,s.filtered,s.truncated,(unsigned long)s.scanMs);
   }
  }
  SurveyAck a;a.role=p.role;a.node=p.node;a.session=session;a.jobNonce=p.jobNonce;
  a.survey=p.survey;a.nonce=p.nonce;a.total=p.total;a.next=s.next;a.complete=s.complete;
  if(dualSurveySign(a))ackChar->setValue((const uint8_t*)&a,sizeof(a));
 }
} surveyHandler;
class HostHandler:public NimBLECharacteristicCallbacks {
 void onWrite(NimBLECharacteristic* c,NimBLEConnInfo& info) override {
  if(info.getConnHandle()!=activeHandle)return;
  const uint8_t invalid=0;hostReplyChar->setValue(&invalid,1);
  GridHostRequest q;const auto bytes=c->getValue();
  if(bytes.size()!=sizeof(q))return;
  memcpy(&q,bytes.data(),sizeof(q));
  if(q.magic!=0xe1||q.version!=1||q.bridge!=bridgeId||!q.controller||q.controller==bridgeId||q.session!=session||!challenge||q.challenge!=challenge||!q.nonce||!gridHostVerify(q,ARRAY_KEY_READY))return;
  challenge=0;clearAuth(); // Host never owns a worker job.
  GridHostReply r;r.bridge=bridgeId;r.controller=q.controller;r.session=session;r.challenge=q.challenge;r.nonce=q.nonce;
  const uint32_t now=millis();
  portENTER_CRITICAL(&registryMux);
  if(guard&&(uint32_t)(now-bootMs)>=BRIDGE_HOLD_MS)guard=false;
  registry.expire(now);r.guard=guard;
  for(unsigned i=0;i<3;++i)r.slots[i].owner=registry.slots[i].owner;
  portEXIT_CRITICAL(&registryMux);
  for(unsigned i=0;i<3;++i){const auto& s=surveys[i];auto& out=r.slots[i];
   if(out.owner&&s.owner==out.owner&&s.complete&&(uint32_t)(now-s.completedAt)<=60000){
    out.survey=s.survey;out.ageMs=now-s.completedAt;out.records=s.total;out.complete=1;out.truncated=s.truncated;
   }
  }
  if(!gridHostSign(r,ARRAY_KEY_READY))return;
  hostAuth=q;hostAuthAt=millis();
  hostReplyChar->setValue((const uint8_t*)&r,sizeof(r));
  Serial.printf("[BRIDGE] HOST STATUS controller=%016llX guard=%u\n",(unsigned long long)q.controller,r.guard);
 }
} hostHandler;
class RecordHandler:public NimBLECharacteristicCallbacks {
 void onWrite(NimBLECharacteristic* c,NimBLEConnInfo& info) override {
  if(info.getConnHandle()!=activeHandle)return;
  const uint8_t invalid=0;recordReplyChar->setValue(&invalid,1);
  GridRecordRequest q;const auto bytes=c->getValue();
  if(bytes.size()!=sizeof(q))return;
  memcpy(&q,bytes.data(),sizeof(q));
  if(!hostAuth.nonce||(uint32_t)(millis()-hostAuthAt)>6000||!gridRecordRequestValid(q,hostAuth,ARRAY_KEY_READY))return;
  const uint32_t now=millis();uint64_t owner=0;bool locked;
  portENTER_CRITICAL(&registryMux);
  registry.expire(now);owner=registry.slots[q.role-1].owner;locked=guard;
  portEXIT_CRITICAL(&registryMux);
  const auto& s=surveys[q.role-1];
  if(locked||owner!=q.owner||s.owner!=q.owner||s.survey!=q.survey||!s.complete||q.offset>s.total||(uint32_t)(now-s.completedAt)>60000)return;
  GridRecordReply r;r.role=q.role;r.bridge=q.bridge;r.controller=q.controller;r.session=q.session;r.hostNonce=q.hostNonce;r.owner=q.owner;r.survey=q.survey;r.nonce=q.nonce;r.offset=q.offset;r.total=s.total;r.truncated=s.truncated;r.ageMs=now-s.completedAt;
  r.count=min((unsigned)HOST_RECORD_PAGE,(unsigned)(s.total-q.offset));
  for(unsigned i=0;i<r.count;++i)memcpy(r.data[i],s.data[q.offset+i],HOST_RECORD_BYTES);
  if(!gridHostSign(r,ARRAY_KEY_READY))return;
  recordReplyChar->setValue((const uint8_t*)&r,sizeof(r));
 }
} recordHandler;
void setup(){
 Serial.begin(115200);bridgeId=ESP.getEfuseMac();
 if(!ARRAY_KEY_READY||!NimBLEDevice::init("GRID-BRIDGE")){Serial.println("[BRIDGE] INIT FAILED");return;}
 session=jobRandom();NimBLEDevice::setMTU(247);
 auto* server=NimBLEDevice::createServer();if(!server)return;
 server->setCallbacks(&serverCallbacks,false);
 auto* svc=server->createService(JOB_SERVICE);if(!svc)return;
 challengeChar=svc->createCharacteristic(JOB_CHALLENGE,NIMBLE_PROPERTY::READ,sizeof(JobChallenge));
 auto* request=svc->createCharacteristic(JOB_REQUEST,NIMBLE_PROPERTY::WRITE,sizeof(JobRequest));
 replyChar=svc->createCharacteristic(JOB_REPLY,NIMBLE_PROPERTY::READ,sizeof(JobReply));
 auto* upload=svc->createCharacteristic(SURVEY_UPLOAD,NIMBLE_PROPERTY::WRITE,sizeof(SurveyUpload));
 ackChar=svc->createCharacteristic(SURVEY_ACK,NIMBLE_PROPERTY::READ,sizeof(SurveyAck));
 auto* hostRequest=svc->createCharacteristic(GRID_HOST_REQUEST,NIMBLE_PROPERTY::WRITE,sizeof(GridHostRequest));
 hostReplyChar=svc->createCharacteristic(GRID_HOST_REPLY,NIMBLE_PROPERTY::READ,sizeof(GridHostReply));
 auto* recordRequest=svc->createCharacteristic(GRID_RECORD_REQUEST,NIMBLE_PROPERTY::WRITE,sizeof(GridRecordRequest));
 recordReplyChar=svc->createCharacteristic(GRID_RECORD_REPLY,NIMBLE_PROPERTY::READ,sizeof(GridRecordReply));
 if(!challengeChar||!request||!replyChar||!upload||!ackChar||!hostRequest||!hostReplyChar||!recordRequest||!recordReplyChar)return;
 recordRequest->setCallbacks(&recordHandler);
 hostRequest->setCallbacks(&hostHandler);
 upload->setCallbacks(&surveyHandler);
 request->setCallbacks(&jobHandler);svc->start();server->start();server->advertiseOnDisconnect(true);
 auto* adv=NimBLEDevice::getAdvertising();if(!adv)return;
 adv->setConnectableMode(BLE_GAP_CONN_MODE_UND);adv->setMinInterval(160);adv->setMaxInterval(240);
 ArrayMsg m;m.kind=JOB_BRIDGE_KIND;m.id=bridgeId;m.seq=1;
 bootMs=millis();
 running=sendMsg(adv,m);
 Serial.printf("[BRIDGE] HOST P4C.1 / %s / NODE=%016llX / BOOT GUARD=%lu\n",running?"ONLINE":"FAILED",(unsigned long long)bridgeId,(unsigned long)BRIDGE_HOLD_MS);
}
void loop(){
 if(!running){delay(1000);return;}
 static uint32_t last=0;const uint32_t now=millis();
 if((uint32_t)(now-last)>=5000){
  last=now;Slot copy[3];bool locked;
  portENTER_CRITICAL(&registryMux);
  if(guard&&(uint32_t)(now-bootMs)>=BRIDGE_HOLD_MS)guard=false;
  registry.expire(now);locked=guard;
  for(unsigned i=0;i<3;++i)copy[i]=registry.slots[i];
  portEXIT_CRITICAL(&registryMux);
  Serial.printf("[BRIDGE] REGISTRY guard=%u 2G=%016llX 5G=%016llX BLE=%016llX\n",(unsigned)locked,(unsigned long long)copy[0].owner,(unsigned long long)copy[1].owner,(unsigned long long)copy[2].owner);
 }
 delay(20);
}
