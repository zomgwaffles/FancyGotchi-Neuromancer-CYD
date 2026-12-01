// GRID_BRIDGE: phase 1, authenticated exclusive job allocation only.
#include "job_protocol.h"
using namespace GridJobs;
static Registry registry;
static uint64_t bridgeId=0,session=0;
static uint32_t bootMs=0;
static bool running=false,guard=true;
static NimBLECharacteristic *challengeChar=nullptr,*replyChar=nullptr;
static uint16_t activeHandle=0xffff;
static uint64_t challenge=0;
static portMUX_TYPE registryMux=portMUX_INITIALIZER_UNLOCKED;
class BridgeServer:public NimBLEServerCallbacks {
 void onConnect(NimBLEServer* s,NimBLEConnInfo& info) override {
  if(activeHandle!=0xffff){s->disconnect(info.getConnHandle());return;}
  activeHandle=info.getConnHandle();challenge=jobRandom();
  JobChallenge c;c.session=session;c.challenge=challenge;
  challengeChar->setValue((const uint8_t*)&c,sizeof(c));
  const uint8_t invalid=0;replyChar->setValue(&invalid,1);
 }
 void onDisconnect(NimBLEServer*,NimBLEConnInfo& info,int) override {
  if(info.getConnHandle()!=activeHandle)return;
  activeHandle=0xffff;challenge=0;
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
  replyChar->setValue((const uint8_t*)&r,sizeof(r));
  Serial.printf("[BRIDGE] JOB node=%016llX role=%s status=%u lease_ms=%lu\n",(unsigned long long)req.node, name(r.role),r.status,(unsigned long)r.leaseMs);
 }
} jobHandler;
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
 if(!challengeChar||!request||!replyChar)return;
 request->setCallbacks(&jobHandler);svc->start();server->start();server->advertiseOnDisconnect(true);
 auto* adv=NimBLEDevice::getAdvertising();if(!adv)return;
 adv->setConnectableMode(BLE_GAP_CONN_MODE_UND);adv->setMinInterval(160);adv->setMaxInterval(240);
 ArrayMsg m;m.kind=JOB_BRIDGE_KIND;m.id=bridgeId;m.seq=1;
 bootMs=millis();
 running=sendMsg(adv,m);
 Serial.printf("[BRIDGE] JOB BENCH / %s / NODE=%016llX / BOOT GUARD=%lu\n",running?"ONLINE":"FAILED",(unsigned long long)bridgeId,(unsigned long)BRIDGE_HOLD_MS);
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
