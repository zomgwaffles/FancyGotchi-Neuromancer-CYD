// GRID_BRIDGE v2 (P5.2F): profile-driven collector scheduler and per-worker
// survey store. Communications only: no RF scanning here.
// Protocol: nodes/PROTOCOL_V2.md. Models: grid_lease.h (registry, leases,
// generations, epochs, profile), grid_survey_store.h (done + staging per
// worker). Mutually invisible with v1 boards (advert version 2 / kind 21,
// new characteristic UUIDs); all boards migrate together (P5.2F plan).
#include <atomic>
#include "array_protocol.h"   // NimBLE, mbedtls, local key (ARRAY_KEY_READY)
#include "grid_survey_store.h"
#include "grid_records.h"
#include "grid_v2_mac.h"
#include <esp_random.h>
#include <esp_heap_caps.h>
#include <freertos/semphr.h>
using namespace GridV2;
using GridScheduler::Profile;

static constexpr uint32_t HOST_AUTH_MS=6000;   // record reads allowed after a host poll
static GridLease::Bridge lease;
static GridSurvey::BridgeStore store;          // 60,456 B static (6 workers, 9 buffers)
static SemaphoreHandle_t lock=nullptr;         // lease + store: GATT callbacks vs loop()
struct Locked {Locked(){xSemaphoreTake(lock,portMAX_DELAY);} ~Locked(){xSemaphoreGive(lock);}};

static uint64_t bridgeId=0,session=0;
static bool running=false;
static NimBLECharacteristic *challengeChar=nullptr,*jobReplyChar=nullptr,*ackChar=nullptr,*hostReplyChar=nullptr,*recordReplyChar=nullptr;
// Connection state: written by NimBLE host-task callbacks; loop() reads
// activeHandle/connectedAt for the link watchdog (and clears a stale handle
// only when the stack reports no connection at all).
static volatile uint16_t activeHandle=0xffff;
static volatile uint32_t connectedAt=0;
// Link counters for the LINK log line (host task increments, loop reads).
static std::atomic<uint32_t> linkConnects{0},linkRefused{0},linkDisconnects{0};static std::atomic<int> linkLastReason{0};
static NimBLEServer* bleServer=nullptr;static NimBLEAdvertising* bleAdv=nullptr;
static GridLease::Challenge challenge;
static HostRequest hostAuth;static uint32_t hostAuthAt=0;
static uint64_t authNode=0,authNonce=0;        // node that completed a job exchange on this connection
struct __attribute__((packed)) ChallengeValue {uint64_t session=0,challenge=0;};
static_assert(sizeof(ChallengeValue)==16,"challenge layout (unchanged from v1)");

static uint64_t random64(){uint64_t x=((uint64_t)esp_random()<<32)|esp_random();return x?x:1;}
static const char* roleName(uint8_t r){switch(r){case 1:return "WIFI_2G";case 2:return "WIFI_5G";case 3:return "BLE";default:return "STANDBY";}}
static const char* profileName(uint8_t p){switch(p){case 0:return "IDLE";case 1:return "GRID_RUN";case 2:return "RF_INTEL";case 3:return "NET_INTEL";case 4:return "GHOST";default:return "?";}}
static const char* statusName(uint8_t s){switch(s){case Standby:return "STANDBY";case Assigned:return "ASSIGNED";case Guard:return "GUARD";case Full:return "FULL";case Incompatible:return "INCOMPATIBLE";default:return "?";}}
static void invalidate(NimBLECharacteristic* c){const uint8_t invalid=0;c->setValue(&invalid,1);}
static void clearAuth(){authNode=0;authNonce=0;hostAuth=HostRequest{};hostAuthAt=0;}
// In a struct: the .ino prototype generator mangles free function templates.
struct Gatt {template<class T> static bool readExact(NimBLECharacteristic* c,T& out){
 const auto v=c->getValue();if(v.size()!=sizeof(T))return false;
 memcpy(&out,v.data(),sizeof(T));return true;
}};

class ServerCallbacks:public NimBLEServerCallbacks {
 void onConnect(NimBLEServer* s,NimBLEConnInfo& info) override {
  if(activeHandle!=0xffff){++linkRefused;s->disconnect(info.getConnHandle());return;}
  ++linkConnects;connectedAt=millis();
  activeHandle=info.getConnHandle();clearAuth();challenge.issue(random64());
  ChallengeValue c;c.session=session;c.challenge=challenge.value;
  challengeChar->setValue((const uint8_t*)&c,sizeof(c));
  invalidate(jobReplyChar);invalidate(ackChar);invalidate(hostReplyChar);invalidate(recordReplyChar);
 }
 void onDisconnect(NimBLEServer*,NimBLEConnInfo& info,int reason) override {
  ++linkDisconnects;linkLastReason=reason;
  if(info.getConnHandle()!=activeHandle)return;
  activeHandle=0xffff;challenge=GridLease::Challenge{};clearAuth();
 }
} serverCallbacks;

class JobHandler:public NimBLECharacteristicCallbacks {
 void onWrite(NimBLECharacteristic* c,NimBLEConnInfo& info) override {
  if(info.getConnHandle()!=activeHandle)return;
  invalidate(jobReplyChar);
  JobRequest q;
  if(!Gatt::readExact(c,q)||!GridV2Mac::verify(q,ARRAY_KEY_READY)||!jobRequestValid(q,bridgeId,session,challenge.value)||!challenge.consume(q.challenge)){
   Serial.println("[BRIDGE] REJECT job request");return;
  }
  const uint32_t now=millis();GridLease::Reply rep;
  {Locked l;rep=lease.worker(q.node,q.capabilities,q.claimedRole,q.claimedGeneration,q.claimedEpoch,now);store.sync(lease,now);}
  JobReply r;r.status=rep.status;r.role=rep.role;r.profile=rep.profile;
  r.bridge=bridgeId;r.node=q.node;r.session=session;r.challenge=q.challenge;r.nonce=q.nonce;
  r.generation=rep.generation;r.epoch=rep.epoch;r.leaseMs=rep.leaseMs;
  if(!jobReplyValid(r,q)||!GridV2Mac::sign(r,ARRAY_KEY_READY)){Serial.println("[BRIDGE] JOB reply not sent");return;}
  if(r.status==Assigned){authNode=q.node;authNonce=q.nonce;}else{authNode=0;authNonce=0;}
  jobReplyChar->setValue((const uint8_t*)&r,sizeof(r));
  Serial.printf("[BRIDGE] JOB node=%016llX caps=%u claim=%s/%lu/%lu -> %s role=%s gen=%lu epoch=%lu profile=%s\n",
   (unsigned long long)q.node,q.capabilities,roleName(q.claimedRole),(unsigned long)q.claimedGeneration,(unsigned long)q.claimedEpoch,
   statusName(r.status),roleName(r.role),(unsigned long)r.generation,(unsigned long)r.epoch,profileName(r.profile));
 }
} jobHandler;

class SurveyHandler:public NimBLECharacteristicCallbacks {
 void onWrite(NimBLECharacteristic* c,NimBLEConnInfo& info) override {
  if(info.getConnHandle()!=activeHandle)return;
  invalidate(ackChar);
  SurveyUpload p;
  if(!Gatt::readExact(c,p)||!GridV2Mac::verify(p,ARRAY_KEY_READY)||!uploadValid(p))return;
  // Only from the node that renewed its job on this connection.
  if(!authNode||p.node!=authNode||p.jobNonce!=authNonce||p.session!=session)return;
  for(unsigned i=0;i<p.count;++i)if(!GridRecords::valid(p.role,p.data[i])){Serial.printf("[BRIDGE] REJECT record node=%016llX survey=%016llX offset=%u\n",(unsigned long long)p.node,(unsigned long long)p.survey,p.offset+i);return;}
  const uint32_t now=millis();GridSurvey::Ack a;
  {
   Locked l;
   lease.tick(now);store.sync(lease,now);
   if(!lease.uploadAllowed(p.node,p.role,p.generation,now))return;   // generation fence
   a=store.upload(p,now);
  }
  if(a.result==GridSurvey::Rejected)return;
  SurveyAck out;GridSurvey::BridgeStore::ack(p,a,out);
  if(!ackValid(out,p)||!GridV2Mac::sign(out,ARRAY_KEY_READY))return;
  ackChar->setValue((const uint8_t*)&out,sizeof(out));
  if(a.result==GridSurvey::Published)
   Serial.printf("[BRIDGE] SURVEY COMPLETE node=%016llX role=%s gen=%lu epoch=%lu survey=%016llX records=%u filtered=%u truncated=%u scan_ms=%lu\n",
    (unsigned long long)p.node,roleName(p.role),(unsigned long)p.generation,(unsigned long)p.epoch,(unsigned long long)p.survey,p.total,p.filtered,p.truncated,(unsigned long)p.scanMs);
  else if(a.result==GridSurvey::Restart)
   Serial.printf("[BRIDGE] SURVEY RESTART node=%016llX survey=%016llX offset=%u\n",(unsigned long long)p.node,(unsigned long long)p.survey,p.offset);
 }
} surveyHandler;

class HostHandler:public NimBLECharacteristicCallbacks {
 void onWrite(NimBLECharacteristic* c,NimBLEConnInfo& info) override {
  if(info.getConnHandle()!=activeHandle)return;
  invalidate(hostReplyChar);
  HostRequest q;
  if(!Gatt::readExact(c,q)||!GridV2Mac::verify(q,ARRAY_KEY_READY)||!hostRequestValid(q,bridgeId,session,challenge.value)||!challenge.consume(q.challenge)){
   Serial.println("[BRIDGE] REJECT host request");return;
  }
  authNode=0;authNonce=0;   // a host never owns a worker job
  const uint32_t now=millis();HostReply r;
  r.bridge=bridgeId;r.controller=q.controller;r.session=session;r.challenge=q.challenge;r.nonce=q.nonce;
  {
   Locked l;
   lease.host(q.controller,Profile(q.profile),(q.flags&HostGridBle)!=0,now);store.sync(lease,now);
   lease.fill(r);store.fill(r,now);
  }
  if(!hostReplyValid(r,q)||!GridV2Mac::sign(r,ARRAY_KEY_READY)){Serial.println("[BRIDGE] HOST reply not sent");return;}
  hostAuth=q;hostAuthAt=now;
  hostReplyChar->setValue((const uint8_t*)&r,sizeof(r));   // 272 B: GATT long read
  Serial.printf("[BRIDGE] HOST controller=%016llX want=%s%s have=%s epoch=%lu guard=%u settled=%u workers=%u unmet=%u\n",
   (unsigned long long)q.controller,profileName(q.profile),(q.flags&HostGridBle)?"":"(BLE OFF)",profileName(r.effectiveProfile),
   (unsigned long)r.epoch,r.guard,(r.flags&HostSettled)?1:0,r.workerCount,r.unmetMask);
 }
} hostHandler;

class RecordHandler:public NimBLECharacteristicCallbacks {
 void onWrite(NimBLECharacteristic* c,NimBLEConnInfo& info) override {
  if(info.getConnHandle()!=activeHandle)return;
  invalidate(recordReplyChar);
  RecordRequest q;const uint32_t now=millis();
  if(!hostAuth.nonce||(uint32_t)(now-hostAuthAt)>HOST_AUTH_MS)return;
  if(!Gatt::readExact(c,q)||!GridV2Mac::verify(q,ARRAY_KEY_READY)||!recordRequestValid(q,hostAuth))return;
  RecordReply r;bool ok;
  {Locked l;lease.tick(now);store.sync(lease,now);ok=store.page(q,lease,now,r);}
  if(!ok||!GridV2Mac::sign(r,ARRAY_KEY_READY))return;
  recordReplyChar->setValue((const uint8_t*)&r,sizeof(r));
 }
} recordHandler;

static bool advertise(NimBLEAdvertising* adv){
 Advert m;m.id=bridgeId;m.seq=1;
 if(!GridV2Mac::sign(m,ARRAY_KEY_READY))return false;
 NimBLEAdvertisementData data;
 if(!data.setFlags(6)||!data.setManufacturerData((const uint8_t*)&m,sizeof(m)))return false;
 adv->stop();return adv->setAdvertisementData(data)&&adv->start();
}

void setup(){
 Serial.begin(115200);bridgeId=ESP.getEfuseMac();
 lock=xSemaphoreCreateMutex();
 if(!lock||!ARRAY_KEY_READY||!NimBLEDevice::init("GRID-BRIDGE")){Serial.println("[BRIDGE] INIT FAILED");return;}
 session=random64();
 {Locked l;lease.begin(millis());store.clear();}
 NimBLEDevice::setMTU(247);
 auto* server=NimBLEDevice::createServer();if(!server)return;
 bleServer=server;
 server->setCallbacks(&serverCallbacks,false);
 auto* svc=server->createService(SERVICE);if(!svc)return;
 challengeChar=svc->createCharacteristic(CHALLENGE,NIMBLE_PROPERTY::READ,sizeof(ChallengeValue));
 auto* jobRequest=svc->createCharacteristic(JOB_REQUEST,NIMBLE_PROPERTY::WRITE,sizeof(JobRequest));
 jobReplyChar=svc->createCharacteristic(JOB_REPLY,NIMBLE_PROPERTY::READ,sizeof(JobReply));
 auto* upload=svc->createCharacteristic(SURVEY_UPLOAD,NIMBLE_PROPERTY::WRITE,sizeof(SurveyUpload));
 ackChar=svc->createCharacteristic(SURVEY_ACK,NIMBLE_PROPERTY::READ,sizeof(SurveyAck));
 auto* hostRequest=svc->createCharacteristic(HOST_REQUEST,NIMBLE_PROPERTY::WRITE,sizeof(HostRequest));
 hostReplyChar=svc->createCharacteristic(HOST_REPLY,NIMBLE_PROPERTY::READ,sizeof(HostReply));
 auto* recordRequest=svc->createCharacteristic(RECORD_REQUEST,NIMBLE_PROPERTY::WRITE,sizeof(RecordRequest));
 recordReplyChar=svc->createCharacteristic(RECORD_REPLY,NIMBLE_PROPERTY::READ,sizeof(RecordReply));
 if(!challengeChar||!jobRequest||!jobReplyChar||!upload||!ackChar||!hostRequest||!hostReplyChar||!recordRequest||!recordReplyChar)return;
 invalidate(jobReplyChar);invalidate(ackChar);invalidate(hostReplyChar);invalidate(recordReplyChar);
 jobRequest->setCallbacks(&jobHandler);upload->setCallbacks(&surveyHandler);
 hostRequest->setCallbacks(&hostHandler);recordRequest->setCallbacks(&recordHandler);
 server->start();server->advertiseOnDisconnect(true);
 auto* adv=NimBLEDevice::getAdvertising();if(!adv)return;
 bleAdv=adv;
 adv->setConnectableMode(BLE_GAP_CONN_MODE_UND);adv->setMinInterval(160);adv->setMaxInterval(240);
 running=advertise(adv);
 Serial.printf("[BRIDGE] GRID-BRIDGE v2 P5.2F / %s / NODE=%016llX / BOOT GUARD=%lu ms / store=%u B free=%u largest=%u\n",
  running?"ONLINE":"FAILED",(unsigned long long)bridgeId,(unsigned long)GridLease::GUARD_MS,(unsigned)sizeof(store),
  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT),(unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT));
}

// Link watchdog (P5.2F F7). The bridge serves one connection at a time and
// does not advertise while connected, so a connection that never ends or an
// advert that fails to restart hides it from every node and the CYD until a
// reset (seen once on hardware after a reflash). Once per second:
// - drop the accepted connection after LINK_MAX_MS (normal: node exchange
//   < 1 s, CYD session <= 6 s host auth);
// - drop any refused peer still connected after LINK_MAX_MS;
// - if the stack reports no connection but activeHandle is still set for
//   LINK_STALE_MS, clear it (missed disconnect) and re-advertise;
// - if nothing is connected and the advert is down for LINK_STALE_MS, restart it.
constexpr uint32_t LINK_MAX_MS=10000,LINK_STALE_MS=2000;
static uint32_t wdDrops=0,wdStale=0,wdAdverts=0;
static void linkWatchdog(uint32_t now){
 static uint32_t staleSince=0,advDownSince=0,strayedSince=0;
 const uint16_t h=activeHandle;const uint32_t at=connectedAt;
 const uint8_t peers=bleServer->getConnectedCount();
 if(h!=0xffff){
  advDownSince=0;
  if(peers==0){
   if(!staleSince)staleSince=now|1;
   else if((uint32_t)(now-staleSince)>=LINK_STALE_MS&&activeHandle==h&&connectedAt==at){
    staleSince=0;++wdStale;
    activeHandle=0xffff;challenge=GridLease::Challenge{};clearAuth();
    Serial.printf("[BRIDGE] WATCHDOG stale conn=%u held_ms=%lu: cleared, advert=%s\n",h,(unsigned long)(now-at),advertise(bleAdv)?"restarted":"FAILED");
    ++wdAdverts;
   }
   return;
  }
  staleSince=0;
  if((uint32_t)(now-at)>=LINK_MAX_MS){
   ++wdDrops;
   const bool ok=bleServer->disconnect(h);
   Serial.printf("[BRIDGE] WATCHDOG drop conn=%u held_ms=%lu disconnect=%s\n",h,(unsigned long)(now-at),ok?"ok":"FAILED");
  }
  return;
 }
 staleSince=0;
 if(peers>0){   // only refused peers are connected
  if(!strayedSince)strayedSince=now|1;
  else if((uint32_t)(now-strayedSince)>=LINK_MAX_MS){
   strayedSince=0;
   for(uint16_t p:bleServer->getPeerDevices()){++wdDrops;Serial.printf("[BRIDGE] WATCHDOG drop refused conn=%u disconnect=%s\n",p,bleServer->disconnect(p)?"ok":"FAILED");}
  }
  return;
 }
 strayedSince=0;
 if(bleAdv->isAdvertising()){advDownSince=0;return;}
 if(!advDownSince){advDownSince=now|1;return;}
 if((uint32_t)(now-advDownSince)<LINK_STALE_MS)return;
 advDownSince=0;++wdAdverts;
 Serial.printf("[BRIDGE] WATCHDOG advert down, idle: restart=%s\n",advertise(bleAdv)?"ok":"FAILED");
}

void loop(){
 if(!running){delay(1000);return;}
 static uint32_t lastTick=0,lastLog=0,lastEpoch=0;
 const uint32_t now=millis();
 if((uint32_t)(now-lastTick)<1000){delay(20);return;}
 lastTick=now;
 linkWatchdog(now);
 // Copy a consistent view under the lock; print outside it.
 struct View {bool guard,settled;uint8_t desired,effective,unmet;bool ble;uint32_t epoch;unsigned n;GridLease::Entry e[GridV2::MAX_WORKERS];unsigned buffers;GridSurvey::Stats stats;} v;
 {
  Locked l;
  lease.tick(now);store.sync(lease,now);
  v.guard=lease.guarded();v.settled=lease.settled();v.desired=lease.desiredProfile();v.effective=lease.effective();
  v.unmet=lease.unmet();v.ble=lease.effectiveGridBle();v.epoch=lease.epoch();v.n=lease.count();
  for(unsigned i=0;i<v.n;++i)v.e[i]=lease.at(i);
  v.buffers=store.buffersInUse();v.stats=store.stats;
 }
 if(v.epoch!=lastEpoch){
  lastEpoch=v.epoch;
  Serial.printf("[BRIDGE] PROFILE epoch=%lu effective=%s%s desired=%s unmet=%u\n",(unsigned long)v.epoch,profileName(v.effective),v.ble?"":"(BLE OFF)",profileName(v.desired),v.unmet);
 }
 if((uint32_t)(now-lastLog)<5000)return;
 lastLog=now;
 Serial.printf("[BRIDGE] REGISTRY guard=%u profile=%s%s desired=%s epoch=%lu settled=%u unmet=%u workers=%u buffers=%u published=%lu restarts=%lu rejected=%lu dropped=%lu evicted=%lu free=%u\n",
  v.guard,profileName(v.effective),v.ble?"":"(BLE OFF)",profileName(v.desired),(unsigned long)v.epoch,v.settled,v.unmet,v.n,v.buffers,
  (unsigned long)v.stats.published,(unsigned long)v.stats.restarts,(unsigned long)v.stats.rejected,(unsigned long)v.stats.dropped,(unsigned long)v.stats.evicted,
  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT));
 Serial.printf("[BRIDGE] LINK connects=%lu refused=%lu disconnects=%lu last_reason=0x%X active=%u advertising=%u wd_drops=%lu wd_stale=%lu wd_adverts=%lu\n",
  (unsigned long)linkConnects.load(),(unsigned long)linkRefused.load(),(unsigned long)linkDisconnects.load(),(unsigned)linkLastReason.load(),activeHandle!=0xffff,(unsigned)bleAdv->isAdvertising(),
  (unsigned long)wdDrops,(unsigned long)wdStale,(unsigned long)wdAdverts);
 for(unsigned i=0;i<v.n;++i){const auto& e=v.e[i];
  Serial.printf("[BRIDGE]   worker=%016llX caps=%u role=%s gen=%lu acked=%u lease_ms=%ld\n",(unsigned long long)e.id,e.caps,roleName(e.role),
   (unsigned long)e.generation,e.acked,(long)(int32_t)(e.leaseUntil-now));
 }
}
