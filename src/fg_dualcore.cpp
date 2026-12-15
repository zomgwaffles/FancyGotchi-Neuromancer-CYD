#include "fg_dualcore.h"
#include "fg_dual_protocol.h"   // local pairing key (FG_DUAL_KEY / FG_DUAL_KEY_READY)
#include "grid_v2_mac.h"        // after the key header
#include "fg_array_records.h"   // GridCydRecords -> GridIngest -> GridProfile -> GridV2
#include <cstdlib>
#include <new>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <cstring>
#include <Preferences.h>
#include <NimBLEDevice.h>
#include <esp_heap_caps.h>
#include <atomic>
#include <esp_bt.h>
#include <esp_system.h>
#include <esp_random.h>
// P5.2F F4: protocol v2 array host. The CYD sends its desired profile with
// every authenticated poll (GridProfile::Controller), observes the bridge's
// profile/epoch in a logical window, and pulls per-worker surveys into a
// bounded GridIngest cache (3 snapshots + 1 staging, heap-allocated while the
// monitor runs, decision D2). Mutually invisible with v1 bridges.
namespace {
using namespace GridV2;
std::atomic<uint32_t> packets{0},lastSeen{0};
std::atomic<int> linkRssi{0};
std::atomic<bool> enabled{false},ghostOn{false},c5On{true};
bool ready=false;
portMUX_TYPE ghostMux=portMUX_INITIALIZER_UNLOCKED;
FGDualCore::GhostStatus ghost;
// Guards the controller/window, the cache pointer and contents, and the host
// snapshot. Short sections only: at most one 3-record page copy per entry.
portMUX_TYPE reportMux=portMUX_INITIALIZER_UNLOCKED;
std::atomic<bool> pullBusy{false},pullCancel{false};
struct HostTarget {ble_addr_t address{};uint64_t bridge=0;};
HostTarget hostTarget{},hostPeer{};
uint32_t hostSeen=0,hostAt=0;
static HostReply hostSnapshot;
static GridProfile::Controller controller;
static GridProfile::Inputs inputs;
static bool controllerOn=false;
bool autoOn=true;
static GridIngest::CydCache* cache=nullptr;
constexpr size_t CACHE_BYTES=sizeof(GridIngest::CydCache);
constexpr uint32_t APP_AUTH_MS=5000;   // inside the bridge's 6 s host auth
constexpr uint32_t PULL_MS=4000;       // per-survey cap, as v1
static const char* roleName(uint8_t r){switch(r){case 1:return "WIFI_2G";case 2:return "WIFI_5G";case 3:return "BLE";default:return "STANDBY";}}
static const char* profileName(uint8_t p){switch(p){case 0:return "IDLE";case 1:return "GRID_RUN";case 2:return "RF_INTEL";case 3:return "NET_INTEL";case 4:return "GHOST";default:return "?";}}
static uint64_t random64(){uint64_t x=((uint64_t)esp_random()<<32)|esp_random();return x?x:1;}
static uint32_t freeHeap(){return heap_caps_get_free_size(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);}
static uint32_t largestBlock(){return heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);}
static void releaseCache(){
 GridIngest::CydCache* old=nullptr;
 portENTER_CRITICAL(&reportMux);old=cache;cache=nullptr;portEXIT_CRITICAL(&reportMux);
 if(old){old->~Cache();heap_caps_free(old);}
}
// Record buffers follow the v1 rule: allocate a survey's exact size only
// while free >= bytes + 32 KB and largest >= bytes + 2 KB (SD and UI keep
// their headroom); otherwise skip that survey this connection.
constexpr size_t PULL_RESERVE=32*1024,PULL_SLACK=2048;
static bool heapAllows(size_t bytes){return freeHeap()>=bytes+PULL_RESERVE&&largestBlock()>=bytes+PULL_SLACK;}
// Free buffers the cache has parked. Never called with reportMux held.
static void reapCache(){
 uint8_t* dead[GridIngest::CydCache::Graves];unsigned n=0;
 portENTER_CRITICAL(&reportMux);if(cache)n=cache->reap(dead,GridIngest::CydCache::Graves);portEXIT_CRITICAL(&reportMux);
 for(unsigned i=0;i<n;++i)heap_caps_free(dead[i]);
}
// D2: the cache object (a few hundred bytes; record buffers are sized per
// survey) exists only while the monitor runs with the array on. Without it
// the host poll (profile requests, status) still works; pulls are skipped.
// Main loop only.
static void ensureCache(){
 if(cache||!autoOn)return;
 static uint32_t lastTry=0;const uint32_t now=millis();
 if(lastTry&&(uint32_t)(now-lastTry)<15000)return;
 lastTry=now;
 if(heapAllows(CACHE_BYTES)){
  void* mem=heap_caps_malloc(CACHE_BYTES,MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
  if(mem){auto* c=new(mem) GridIngest::CydCache();portENTER_CRITICAL(&reportMux);cache=c;portEXIT_CRITICAL(&reportMux);lastTry=0;}
 }
 Serial.printf("[ARRAY] record cache %s bytes=%u free=%u largest=%u\n",cache?"ALLOCATED":"UNAVAILABLE",(unsigned)CACHE_BYTES,(unsigned)freeHeap(),(unsigned)largestBlock());
}
// One survey: RecordRequest pages into the cache's staging buffer, published
// by finish() only when complete; any fault keeps the previous snapshot.
static bool pullWorker(NimBLERemoteCharacteristic* req,NimBLERemoteCharacteristic* rep,
 const HostRequest& h,const HostReply& r,unsigned index,uint32_t sentAt){
 const WorkerSlot& slot=r.workers[index];
 const uint32_t start=millis();unsigned offset=0;bool ok=true;
 while(offset<slot.records){
  if(pullCancel.load()||!enabled.load()||(uint32_t)(millis()-start)>PULL_MS||(uint32_t)(millis()-sentAt)>=APP_AUTH_MS){ok=false;break;}
  RecordRequest q;q.bridge=h.bridge;q.controller=h.controller;q.session=h.session;q.hostNonce=h.nonce;
  q.worker=slot.worker;q.survey=slot.survey;q.generation=slot.generation;q.offset=uint16_t(offset);q.nonce=random64();
  if(!GridV2Mac::sign(q,FG_DUAL_KEY_READY)||!req->writeValue((const uint8_t*)&q,sizeof(q),true)){ok=false;break;}
  const auto value=rep->readValue();RecordReply page;
  if(value.size()!=sizeof(page)){ok=false;break;}
  memcpy(&page,value.data(),sizeof(page));
  if(!GridV2Mac::verify(page,FG_DUAL_KEY_READY)||!recordReplyValid(page,q,slot)){ok=false;break;}
  GridIngest::Result res=GridIngest::Idle;
  portENTER_CRITICAL(&reportMux);if(cache)res=cache->page(page);portEXIT_CRITICAL(&reportMux);
  if(res!=GridIngest::Ok){
   Serial.printf("[ARRAY RECORD] REJECT worker=%016llX offset=%u result=%u\n",(unsigned long long)slot.worker,offset,(unsigned)res);
   ok=false;break;
  }
  offset+=page.count;
 }
 GridIngest::Result res=GridIngest::Idle;
 portENTER_CRITICAL(&reportMux);
 if(cache)res=cache->finish();   // incomplete -> aborted, previous snapshot kept
 portEXIT_CRITICAL(&reportMux);
 const bool done=ok&&res==GridIngest::Committed;
 if(done)Serial.printf("[ARRAY RECORD] COMPLETE worker=%016llX role=%s gen=%lu records=%u truncated=%u elapsed_ms=%lu free=%u\n",
  (unsigned long long)slot.worker,roleName(slot.role),(unsigned long)slot.generation,slot.records,(slot.flags&SlotTruncated)?1:0,(unsigned long)(millis()-start),(unsigned)freeHeap());
 else if(!pullCancel.load())Serial.printf("[ARRAY RECORD] INCOMPLETE worker=%016llX received=%u/%u result=%u; retained previous snapshot\n",
  (unsigned long long)slot.worker,offset,slot.records,(unsigned)res);
 return done;
}
// Missing roles first, then workers with no snapshot, then the oldest
// (GridIngest::Cache::plan); at most one attempt per worker per connection.
static void pullRecords(NimBLERemoteService* svc,const HostRequest& h,const HostReply& r,uint32_t sentAt){
 if(r.guard||pullCancel.load())return;
 auto* req=svc->getCharacteristic(RECORD_REQUEST);
 auto* rep=svc->getCharacteristic(RECORD_REPLY);
 if(!req||!rep||!req->canWrite()||!rep->canRead()){Serial.println("[ARRAY RECORD] record service unavailable");return;}
 uint8_t tried=0;unsigned attempted=0,completed=0,deferred=0;
 while(!pullCancel.load()&&enabled.load()&&(uint32_t)(millis()-sentAt)<APP_AUTH_MS){
  reapCache();   // free what the cache let go of before allocating
  int i=-1;bool begun=false;
  portENTER_CRITICAL(&reportMux);
  if(cache)i=cache->plan(r,controller.window,sentAt,millis(),tried);
  portEXIT_CRITICAL(&reportMux);
  if(i<0)break;
  tried|=uint8_t(1u<<i);++attempted;
  // Allocate outside the lock, sized to this survey; heap_caps_malloc is not
  // allowed inside a critical section.
  const size_t bytes=GridIngest::CydCache::bytesFor(r,unsigned(i));uint8_t* mem=nullptr;
  if(bytes){
   if(heapAllows(bytes))mem=(uint8_t*)heap_caps_malloc(bytes,MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT);
   if(!mem){++deferred;Serial.printf("[ARRAY RECORD] low heap; deferred worker=%016llX bytes=%u free=%u largest=%u\n",
    (unsigned long long)r.workers[i].worker,(unsigned)bytes,(unsigned)freeHeap(),(unsigned)largestBlock());continue;}
  }
  portENTER_CRITICAL(&reportMux);
  if(cache)begun=cache->begin(r,unsigned(i),controller.window,sentAt,mem);
  portEXIT_CRITICAL(&reportMux);
  if(!begun){if(mem)heap_caps_free(mem);continue;}
  Serial.printf("[ARRAY RECORD] BEGIN worker=%016llX role=%s records=%u free=%u largest=%u\n",
   (unsigned long long)r.workers[i].worker,roleName(r.workers[i].role),r.workers[i].records,(unsigned)freeHeap(),(unsigned)largestBlock());
  if(pullWorker(req,rep,h,r,unsigned(i),sentAt))++completed;
 }
 reapCache();
 size_t held=0;portENTER_CRITICAL(&reportMux);if(cache)held=cache->held();portEXIT_CRITICAL(&reportMux);
 Serial.printf("[ARRAY RECORD] BATCH attempted=%u completed=%u deferred=%u held=%u elapsed_ms=%lu free=%u largest=%u\n",
  attempted,completed,deferred,(unsigned)held,(unsigned long)(millis()-sentAt),(unsigned)freeHeap(),(unsigned)largestBlock());
}
static void hostTask(void*){
 const HostTarget t=hostTarget;
 bool ok=false;HostReply r;HostRequest q;uint32_t sentAt=0,replyAt=0;
 NimBLEClient* client=NimBLEDevice::createClient();
 do{
  if(!client||pullCancel.load())break;
  client->setConnectTimeout(3000);
  if(!client->connect(NimBLEAddress(t.address),true,false,true))break;
  auto* svc=client->getService(SERVICE);if(!svc)break;
  auto* cc=svc->getCharacteristic(CHALLENGE);
  auto* rq=svc->getCharacteristic(HOST_REQUEST);
  auto* rp=svc->getCharacteristic(HOST_REPLY);
  if(!cc||!rq||!rp||!cc->canRead()||!rq->canWrite()||!rp->canRead()||pullCancel.load())break;
  struct __attribute__((packed)) {uint64_t session=0,challenge=0;} c;
  static_assert(sizeof(c)==16,"challenge layout (unchanged from v1)");
  const auto cv=cc->readValue();if(cv.size()!=sizeof(c))break;
  memcpy(&c,cv.data(),sizeof(c));if(!c.session||!c.challenge)break;
  q.bridge=t.bridge;q.controller=ESP.getEfuseMac();q.session=c.session;q.challenge=c.challenge;q.nonce=random64();
  portENTER_CRITICAL(&reportMux);controller.request(q);portEXIT_CRITICAL(&reportMux);
  if(!GridV2Mac::sign(q,FG_DUAL_KEY_READY))break;
  sentAt=millis();   // before the bridge computes ageMs: receipt bound never later than truth
  if(!rq->writeValue(reinterpret_cast<const uint8_t*>(&q),sizeof(q),true))break;
  const auto rv=rp->readValue();   // 272 B: NimBLE completes the GATT long read
  if(rv.size()!=sizeof(r))break;
  memcpy(&r,rv.data(),sizeof(r));
  replyAt=millis();ok=GridV2Mac::verify(r,FG_DUAL_KEY_READY)&&hostReplyValid(r,q);
  if(ok&&!pullCancel.load()&&enabled.load()){
   portENTER_CRITICAL(&reportMux);
   controller.window.observe(r,sentAt,replyAt);
   if(cache)cache->sync(r,controller.window,replyAt);
   portEXIT_CRITICAL(&reportMux);
   pullRecords(svc,q,r,sentAt);
  }
 }while(false);
 if(client){if(client->isConnected())client->disconnect();NimBLEDevice::deleteClient(client);}
 GridProfile::State state=GridProfile::Offline;
 portENTER_CRITICAL(&reportMux);
 ok=ok&&!pullCancel.load()&&enabled.load();
 if(ok){hostSnapshot=r;hostAt=replyAt;lastSeen.store(hostAt);packets.fetch_add(1);}
 state=controller.window.state(millis());
 portEXIT_CRITICAL(&reportMux);
 if(ok){
  Serial.printf("[ARRAY HOST] VERIFIED bridge=%016llX guard=%u want=%s%s have=%s%s epoch=%lu settled=%u workers=%u unmet=%u window=%s\n",
   (unsigned long long)t.bridge,r.guard,profileName(q.profile),(q.flags&HostGridBle)?"":"(BLE OFF)",profileName(r.effectiveProfile),(r.flags&HostGridBle)?"":"(BLE OFF)",
   (unsigned long)r.epoch,(r.flags&HostSettled)?1:0,r.workerCount,r.unmetMask,GridCydRecords::stateName(state));
  for(unsigned i=0;i<r.workerCount&&i<MAX_WORKERS;++i){const auto& s=r.workers[i];
   Serial.printf("[ARRAY HOST] worker=%016llX role=%s caps=%u gen=%lu acked=%u complete=%u records=%u age_ms=%lu survey_epoch=%lu truncated=%u\n",
    (unsigned long long)s.worker,roleName(s.role),s.capabilities,(unsigned long)s.generation,(s.flags&SlotAcked)?1:0,(s.flags&SlotComplete)?1:0,
    s.records,(unsigned long)s.ageMs,(unsigned long)s.surveyEpoch,(s.flags&SlotTruncated)?1:0);
  }
 }else if(!pullCancel.load())Serial.println("[ARRAY HOST] poll failed; retry scheduled");
 // stop() defers freeing the cache to here while this task owns it.
 if(!enabled.load())releaseCache();
 pullBusy.store(false);vTaskDelete(nullptr);
}
NimBLEScan* scanner=nullptr;
RTC_NOINIT_ATTR uint32_t initGuard;
class Receiver:public NimBLEScanCallbacks {
 void onResult(const NimBLEAdvertisedDevice* d) override {
  if(!enabled.load())return;
  if(ghostOn.load()){
    const int rssi=d->getRSSI();
    const bool manufacturer=d->haveManufacturerData();
    portENTER_CRITICAL(&ghostMux);
    if(ghostOn.load()){
      ++ghost.advertisements;if(manufacturer)++ghost.manufacturer;
      if(rssi>=-60)++ghost.strong;else if(rssi>=-80)++ghost.medium;else ++ghost.weak;
    }
    portEXIT_CRITICAL(&ghostMux);
  }
  if(!c5On.load()||!d->haveManufacturerData())return;
  const auto data=d->getManufacturerData();
  if(data.size()!=sizeof(Advert))return;
  Advert a;memcpy(&a,data.data(),sizeof(a));
  if(!advertValid(a)||!GridV2Mac::verify(a,FG_DUAL_KEY_READY))return;
  const uint32_t now=millis();
  portENTER_CRITICAL(&reportMux);
  if(!hostSeen||hostPeer.bridge==a.id||now-hostSeen>35000){
    hostPeer.address=*d->getAddress().getBase();hostPeer.bridge=a.id;hostSeen=now;
    linkRssi.store(d->getRSSI());
  }
  portEXIT_CRITICAL(&reportMux);
 }
} receiver;
uint32_t nextScan=0;
bool attempted=false;
bool lastAllowed=false;
uint32_t nextAttempt=0;
enum class ReceiverIssue:uint8_t { None, LowHeap, Quarantine, InitFailed, NoScanner, ScanFailed };
ReceiverIssue receiverIssue=ReceiverIssue::None;
bool maintainSeen=false;
}
namespace FGArrayRecords {
unsigned entries(uint8_t roleMask,GridCydRecords::Snapshot* out,unsigned cap){
 unsigned n=0;
 portENTER_CRITICAL(&reportMux);
 if(cache&&enabled.load()&&c5On.load())n=GridCydRecords::entries(*cache,millis(),roleMask,out,cap);
 portEXIT_CRITICAL(&reportMux);return n;
}
bool entryRecord(const GridCydRecords::Snapshot& s,uint16_t index,uint8_t (&out)[RecordBytes]){
 bool ok=false;
 portENTER_CRITICAL(&reportMux);
 if(cache&&enabled.load()&&c5On.load())ok=GridCydRecords::record(*cache,s,index,out);
 portEXIT_CRITICAL(&reportMux);return ok;
}
GridIngest::RoleStatus coverage(uint8_t role){
 GridIngest::RoleStatus s;if(role<1||role>3)return s;
 portENTER_CRITICAL(&reportMux);
 if(cache&&enabled.load()&&c5On.load())s=cache->role(GridScheduler::Role(role),controller.window,millis());
 portEXIT_CRITICAL(&reportMux);return s;
}
GridProfile::State window(){
 GridProfile::State s=GridProfile::Offline;
 portENTER_CRITICAL(&reportMux);
 if(enabled.load()&&c5On.load()&&controllerOn)s=controller.window.state(millis());
 portEXIT_CRITICAL(&reportMux);return s;
}
}
namespace FGDualCore {
void setGhostEnabled(bool on){const bool previous=ghostOn.exchange(on);if(on&&!previous)resetGhost();}
void resetGhost(){portENTER_CRITICAL(&ghostMux);ghost={};portEXIT_CRITICAL(&ghostMux);}
GhostStatus ghostStatus(){
 portENTER_CRITICAL(&ghostMux);GhostStatus s=ghost;portEXIT_CRITICAL(&ghostMux);
 s.listening=ghostOn.load()&&enabled.load()&&!pullBusy.load()&&scanner&&scanner->isScanning();return s;
}
void setSelection(bool runActive,bool gridBle,uint8_t windowPage){
 GridProfile::Inputs in;in.runActive=runActive;in.gridBle=gridBle;in.program=GridProfile::programForWindow(windowPage);
 const auto next=GridProfile::select(in);
 if(next==GridProfile::select(inputs))return;
 inputs=in;bool changed=false;
 const uint32_t now=millis();
 portENTER_CRITICAL(&reportMux);
 if(controllerOn){changed=controller.update(in,now);if(changed&&cache)cache->retire(controller.window,now);}
 portEXIT_CRITICAL(&reportMux);
 Serial.printf("[ARRAY] SELECT profile=%s%s%s\n",profileName(next.profile),next.profile==GridScheduler::GridRun&&!next.gridBle?"(BLE OFF)":"",changed?" / window reopened":"");
}
void begin(){
 Preferences p;
 if(p.begin("fg-dual",true)){autoOn=p.getBool("auto",true);p.end();}
 c5On.store(autoOn);
 Serial.printf("[DUAL] auto monitor=%s / ARRAY HOST v2 P5.2F\n",autoOn?"ON":"OFF");
}
bool autoEnabled(){return autoOn;}
bool setAutoEnabled(bool on){
 if(on==autoOn)return true;
 Preferences p;if(!p.begin("fg-dual",false)){Serial.println("[DUAL] setting save failed");return false;}
 const bool saved=p.putBool("auto",on)==1;p.end();
 if(!saved){Serial.println("[DUAL] setting save failed");return false;}
 autoOn=on;c5On.store(on);nextAttempt=0;
 if(!on)stop();
 Serial.printf("[DUAL] auto monitor=%s\n",autoOn?"ON":"OFF");return true;
}
void maintain(bool allowed){
 maintainSeen=true;
 // A stop() that raced the host task's exit leaves the cache to free here.
 if(!enabled.load()&&!pullBusy.load()&&cache)releaseCache();
 if(!allowed||(!autoOn&&!ghostOn.load())){if(enabled.load())stop();lastAllowed=false;return;}
 const uint32_t now=millis();
 if(!lastAllowed){nextAttempt=now;lastAllowed=true;}
 if(!enabled.load()&&(int32_t)(now-nextAttempt)>=0){nextAttempt=now+15000;start();}
 tick();
}
void start(){
 if(enabled.load())return;
 if(!ready){
  if(esp_reset_reason()==ESP_RST_POWERON&&!attempted)initGuard=0;
  if(initGuard==0x44434f52){receiverIssue=ReceiverIssue::Quarantine;Serial.println("[DUAL] BLE init quarantined; power cycle required");return;}
  if(freeHeap()<64*1024||largestBlock()<24*1024){
    receiverIssue=ReceiverIssue::LowHeap;Serial.printf("[DUAL] insufficient internal heap free=%u largest=%u\n",(unsigned)freeHeap(),(unsigned)largestBlock());return;
  }
  initGuard=0x44434f52;attempted=true;
  Serial.printf("[DUAL] controller=%d internal=%u largest=%u IDF=%s\n",(int)esp_bt_controller_get_status(),(unsigned)freeHeap(),(unsigned)largestBlock(),esp_get_idf_version());Serial.flush();
  if(!NimBLEDevice::init("")){receiverIssue=ReceiverIssue::InitFailed;Serial.println("[DUAL] NimBLE init failed; restart required");return;}
  NimBLEDevice::setMTU(247);scanner=NimBLEDevice::getScan();
  if(!scanner){receiverIssue=ReceiverIssue::NoScanner;initGuard=0;Serial.println("[DUAL] BLE scanner unavailable");return;}
  scanner->setScanCallbacks(&receiver,true);scanner->setActiveScan(false);
  scanner->setInterval(160);scanner->setWindow(64);scanner->setDuplicateFilter(false);scanner->setMaxResults(0);
  ready=true;initGuard=0;
  Serial.printf("[DUAL] after BLE init free=%u largest=%u\n",(unsigned)freeHeap(),(unsigned)largestBlock());
 }
 if(pullBusy.load())return;
 ensureCache();
 packets.store(0);lastSeen.store(0);nextScan=0;
 const uint32_t now=millis();
 portENTER_CRITICAL(&reportMux);
 hostSeen=hostAt=0;hostPeer=HostTarget{};hostSnapshot=HostReply{};
 controller.begin(inputs,now);controllerOn=true;
 if(cache)cache->clear();
 portEXIT_CRITICAL(&reportMux);
 receiverIssue=ReceiverIssue::None;enabled.store(true);
 Serial.println("[DUAL] heartbeat monitor enabled");
}
void stop(){
 enabled.store(false);pullCancel.store(true);
 portENTER_CRITICAL(&reportMux);
 if(cache)cache->clear();
 controllerOn=false;hostAt=0;hostSnapshot=HostReply{};
 portEXIT_CRITICAL(&reportMux);
 if(scanner&&!pullBusy.load()&&scanner->isScanning())scanner->stop();
 if(!pullBusy.load())releaseCache();   // else the host task frees it on exit
 Serial.println("[DUAL] heartbeat monitor stopped");
}
void tick(){
 if(!enabled.load()||!scanner||pullBusy.load())return;
 const uint32_t now=millis();
 HostTarget ht{};bool hostEligible=false,pollDue=false;
 portENTER_CRITICAL(&reportMux);
 if(autoOn&&FG_DUAL_KEY_READY&&hostSeen&&(uint32_t)(now-hostSeen)<20000){ht=hostPeer;hostEligible=true;}
 if(hostEligible&&controllerOn&&controller.poller.ready(now)){pollDue=true;controller.poller.sent(now,esp_random()%2001);}
 portEXIT_CRITICAL(&reportMux);
 if(pollDue){
   ensureCache();
   if(freeHeap()>=24*1024&&largestBlock()>=10*1024){
     if(scanner->isScanning())scanner->stop();
     if(!scanner->isScanning()){
       hostTarget=ht;pullCancel.store(false);pullBusy.store(true);
       if(xTaskCreate(hostTask,"array-host",6144,nullptr,1,nullptr)==pdPASS)return;
       pullBusy.store(false);Serial.println("[ARRAY HOST] worker allocation failed");
     }
   }else Serial.println("[ARRAY HOST] low heap; poll deferred");
 }
 if(!scanner->isScanning()&&(int32_t)(now-nextScan)>=0){nextScan=now+1000;if(!scanner->start(0,false,true)){receiverIssue=ReceiverIssue::ScanFailed;Serial.println("[DUAL] scan start failed");}else receiverIssue=ReceiverIssue::None;}
 else if(scanner->isScanning()&&receiverIssue==ReceiverIssue::ScanFailed)receiverIssue=ReceiverIssue::None;
}
bool transferBusy(){return pullBusy.load();}
ArrayStatus arrayStatus(){
 ArrayStatus a; a.busy=pullBusy.load();
 portENTER_CRITICAL(&reportMux);
 const uint32_t now=millis(),age=now-hostAt;
 if(c5On.load()&&enabled.load()&&hostAt&&age<35000){
   const auto& r=hostSnapshot;
   a.verified=true;a.bridge=r.bridge;a.guard=r.guard;a.ageMs=age;a.settled=(r.flags&HostSettled)!=0;
   a.workers=r.workerCount;a.desired=r.desiredProfile;a.effective=r.effectiveProfile;a.unmet=r.unmetMask;a.epoch=r.epoch;
   // Workers are sorted by id: one row per worker, the first 3 shown.
   for(unsigned i=0;i<r.workerCount&&i<MAX_WORKERS;++i){
     const auto& s=r.workers[i];const bool roled=s.role>=1&&s.role<=3;
     if(roled)++a.assigned;
     if(a.shown>=3){++a.extra;continue;}
     auto& d=a.slots[a.shown++];d.owner=s.worker;d.role=roled?s.role:0;
     if(roled&&(s.flags&SlotComplete)){d.ageMs=s.ageMs+age;d.complete=d.ageMs<=RETAIN_MS;}
     if(d.complete){d.records=s.records;d.truncated=(s.flags&SlotTruncated)!=0;}
   }
 }
 if(controllerOn)a.window=controller.window.state(now);
 portEXIT_CRITICAL(&reportMux);return a;
}
// Compatibility API for existing UI/logging callers. No remote record import until P4C.
// Never advertise summary counts as actual records or write synthetic observations.
SurveyStatus surveyStatus(){SurveyStatus s;s.busy=pullBusy.load();return s;}
size_t copySurvey(DualAP*,size_t){return 0;}
bool surveyRecord(uint32_t,uint32_t,uint16_t,DualAP&){return false;}
Status status(){
 Status s;s.enabled=enabled.load()&&autoOn;s.ready=ready;s.rssi=linkRssi.load();s.keyReady=FG_DUAL_KEY_READY;
 const uint32_t now=millis();
 portENTER_CRITICAL(&reportMux);
 s.count=packets.load();s.reports=s.count;s.lastSeen=lastSeen.load();s.reportAt=hostAt;
 s.verified=s.enabled&&hostAt&&(uint32_t)(now-hostAt)<35000;
 portEXIT_CRITICAL(&reportMux);
 if(!autoOn){s.link=LinkState::Off;s.reason="OFF";}
 else if(maintainSeen&&!lastAllowed){s.link=LinkState::Paused;s.reason="RADIO PAUSED";}
 else if(!s.keyReady){s.link=LinkState::Fault;s.reason="NO KEY";}
 else if(receiverIssue==ReceiverIssue::Quarantine||receiverIssue==ReceiverIssue::InitFailed){s.link=LinkState::Fault;s.reason=receiverIssue==ReceiverIssue::Quarantine?"POWER CYCLE":"BLE INIT FAILED";}
 else if(s.verified){s.link=LinkState::Linked;s.reason="ARRAY LINKED";}
 else if(receiverIssue==ReceiverIssue::LowHeap||receiverIssue==ReceiverIssue::NoScanner){s.link=LinkState::Retrying;s.reason=receiverIssue==ReceiverIssue::LowHeap?"LOW HEAP":"NO SCANNER";if((int32_t)(nextAttempt-now)>0)s.retryMs=nextAttempt-now;}
 else if(receiverIssue==ReceiverIssue::ScanFailed){s.link=LinkState::Retrying;s.reason="BLE SCAN RETRY";if((int32_t)(nextScan-now)>0)s.retryMs=nextScan-now;}
 else if(s.enabled&&s.reportAt){s.link=LinkState::Retrying;s.reason="SIGNAL LOST";}
 else{s.link=LinkState::Connecting;s.reason=s.enabled?"SEARCHING":"STARTING";}
 return s;
}
}
