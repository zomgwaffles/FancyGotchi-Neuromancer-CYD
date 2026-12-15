// GRID_NODE v2 (P5.2F): lease-gated passive RF surveys and delivery.
// Protocol: nodes/PROTOCOL_V2.md. Model: grid_lease.h (GridLease::Node: role,
// generation, epoch, lease deadline). Mutually invisible with v1 boards
// (advert version 2 / kind 21, new characteristic UUIDs); all boards migrate
// together (P5.2F plan). Scan code (Wi-Fi band split, BLE record build) is
// unchanged from v1; records use the shared grid_records.h layouts.
#include "array_protocol.h"   // NimBLE, mbedtls, local key (ARRAY_KEY_READY)
#include "grid_lease.h"
#include "grid_records.h"
#include "grid_v2_mac.h"
#include <WiFi.h>
#include <esp_wifi.h>
#include <esp_random.h>
#include <soc/soc_caps.h>
using namespace GridV2;
namespace GS=GridScheduler;

// Capabilities from the SoC build constants, not assumed per unit.
static constexpr uint8_t CAPS=GS::roleBit(GS::Wifi2G)
#if defined(SOC_WIFI_SUPPORT_5G) && SOC_WIFI_SUPPORT_5G
 |GS::roleBit(GS::Wifi5G)
#endif
#if defined(SOC_BLE_SUPPORTED) && SOC_BLE_SUPPORTED
 |GS::roleBit(GS::Ble)
#endif
 ;
static_assert(CAPS&&!(CAPS&~GS::All),"capabilities");

static NimBLEClient* client=nullptr;
static NimBLEScan* scanner=nullptr;
static uint64_t nodeId=0,pinnedBridge=0;
static GridLease::Node lease;
static GridLease::Pace pace;   // when to connect / survey (grid_lease.h, P5.2F F7)
static bool running=false;
static bool surveyPending=false,wifiScanning=false,wifiOn=false;
static uint8_t radioRole=GS::Standby;
static uint32_t scanStarted=0,survey=0;
static constexpr uint32_t WIFI_BUDGET_MS=6500, BLE_BUDGET_MS=4000;
static constexpr uint32_t WIFI_LIMIT_MS=6000, BLE_SCAN_MS=3000;
static constexpr unsigned SURVEY_CAP=GridV2::RECORD_CAP;
// Assignment in force when the current scan started.
static uint8_t scanRole=GS::Standby;
static uint32_t scanGeneration=0,scanEpoch=0;
// Held snapshot, tagged with the scan-start generation and epoch.
static uint8_t snapshot[SURVEY_CAP][GridV2::RECORD_BYTES];
static uint64_t snapshotId=0;
static uint32_t snapshotAt=0,snapshotScanMs=0,snapshotGeneration=0,snapshotEpoch=0;
static uint16_t snapshotTotal=0,snapshotNext=0,snapshotFiltered=0;
static uint8_t snapshotRole=GS::Standby,snapshotTruncated=0;
struct __attribute__((packed)) ChallengeValue {uint64_t session=0,challenge=0;};
static_assert(sizeof(ChallengeValue)==16,"challenge layout (unchanged from v1)");

static uint64_t random64(){uint64_t x=((uint64_t)esp_random()<<32)|esp_random();return x?x:1;}
static const char* roleName(uint8_t r){switch(r){case 1:return "WIFI_2G";case 2:return "WIFI_5G";case 3:return "BLE";default:return "STANDBY";}}
static const char* profileName(uint8_t p){switch(p){case 0:return "IDLE";case 1:return "GRID_RUN";case 2:return "RF_INTEL";case 3:return "NET_INTEL";case 4:return "GHOST";default:return "?";}}
static const char* statusName(uint8_t s){switch(s){case Standby:return "STANDBY";case Assigned:return "ASSIGNED";case Guard:return "GUARD";case Full:return "FULL";case Incompatible:return "INCOMPATIBLE";default:return "?";}}
// In a struct: the .ino prototype generator mangles free function templates.
struct Gatt {template<class T> static bool readExact(NimBLERemoteCharacteristic* c,T& out){
 const auto v=c->readValue();if(v.size()!=sizeof(T))return false;
 memcpy(&out,v.data(),sizeof(T));return true;
}};
// Authenticated 26-byte grid advert (any version): v2 bridge discovery, and
// excluded from BLE surveys as in v1.
static bool gridAdvert(const NimBLEAdvertisedDevice* d,Advert& m){
 if(!d||!d->haveManufacturerData())return false;
 const auto v=d->getManufacturerData();if(v.size()!=sizeof(m))return false;
 memcpy(&m,v.data(),sizeof(m));return GridV2Mac::verify(m,ARRAY_KEY_READY);
}

static void dropSnapshot(const char* why){
 if(snapshotId)Serial.printf("[NODE] SURVEY DROP reason=%s survey=%016llX gen=%lu next=%u/%u\n",why,(unsigned long long)snapshotId,(unsigned long)snapshotGeneration,snapshotNext,snapshotTotal);
 snapshotId=0;snapshotNext=0;
}
static bool budget(uint32_t ms){
 return lease.active(millis())&&(int32_t)(lease.deadline-millis())>(int32_t)ms;
}
// True while the assignment the scan started under is still current.
static bool scanCurrent(){return lease.snapshotUsable(scanRole,scanGeneration,millis());}
static void freeze(unsigned count,unsigned filtered,bool truncated,uint32_t ms){
 snapshotId=random64();snapshotAt=millis();snapshotScanMs=ms;snapshotTotal=count;
 snapshotNext=0;snapshotFiltered=filtered;snapshotRole=scanRole;snapshotTruncated=truncated;
 snapshotGeneration=scanGeneration;snapshotEpoch=scanEpoch;
 pace.surveyReady(millis(),esp_random());   // deliver it soon; that exchange also renews
}
static void stopRadio(){
 if(wifiScanning){esp_wifi_scan_stop();WiFi.scanDelete();wifiScanning=false;}
 if(wifiOn){WiFi.mode(WIFI_OFF);wifiOn=false;}
 radioRole=GS::Standby;surveyPending=false;
}
static bool configureRadio(){
 const uint8_t role=lease.role;
 if(radioRole==role)return true;
 if(wifiScanning||wifiOn)stopRadio();
 if(role==GS::Ble){radioRole=role;return true;}
 if(role!=GS::Wifi2G&&role!=GS::Wifi5G)return false;
 WiFi.persistent(false);
 if(!WiFi.mode(WIFI_STA)){Serial.println("[NODE] WIFI MODE FAILED");return false;}
 wifiOn=true;
 WiFi.setAutoReconnect(false);WiFi.disconnect(false,false);
 auto band=role==GS::Wifi2G?WIFI_BAND_MODE_2G_ONLY:WIFI_BAND_MODE_5G_ONLY;
 if(esp_wifi_set_band_mode(band)!=ESP_OK){
  Serial.println("[NODE] BAND CONFIG FAILED");stopRadio();return false;
 }
 radioRole=role;return true;
}
static void expireRole(){
 const uint8_t old=lease.role;
 if(lease.expire(millis())){
  Serial.printf("[NODE] LEASE EXPIRED role=%s -> STANDBY\n",roleName(old));stopRadio();dropSnapshot("lease expired");
 }
}
// Bound work per connection (<=4 pages); a partial upload resumes after the
// next job renewal. The bridge's next offset is authoritative (next=0 after a
// bridge-side restart rewinds the upload).
static void uploadSurvey(NimBLERemoteService* svc,const JobRequest& q){
 if(!snapshotId)return;
 if(!lease.snapshotUsable(snapshotRole,snapshotGeneration,millis())){dropSnapshot("assignment changed");return;}
 if((uint32_t)(millis()-snapshotAt)>=RETAIN_MS){dropSnapshot("retention expired");return;}
 auto* up=svc->getCharacteristic(SURVEY_UPLOAD);auto* ack=svc->getCharacteristic(SURVEY_ACK);
 if(!up||!ack){Serial.println("[NODE] upload service unavailable");return;}
 for(unsigned attempt=0;attempt<4&&client->isConnected()&&budget(2500);++attempt){
  SurveyUpload p;p.role=snapshotRole;p.node=nodeId;p.session=q.session;p.jobNonce=q.nonce;
  p.survey=snapshotId;p.nonce=random64();p.generation=snapshotGeneration;p.epoch=snapshotEpoch;
  p.total=snapshotTotal;p.offset=snapshotNext;p.filtered=snapshotFiltered;p.scanMs=snapshotScanMs;p.truncated=snapshotTruncated;
  p.count=min((unsigned)GridV2::RECORD_PAGE,(unsigned)(p.total-p.offset));
  for(unsigned i=0;i<p.count;++i)memcpy(p.data[i],snapshot[p.offset+i],GridV2::RECORD_BYTES);
  if(!uploadValid(p)||!GridV2Mac::sign(p,ARRAY_KEY_READY)||!up->writeValue((const uint8_t*)&p,sizeof(p),true))break;
  SurveyAck a;
  if(!Gatt::readExact(ack,a)||!GridV2Mac::verify(a,ARRAY_KEY_READY)||!ackValid(a,p))break;
  if(a.complete){
   Serial.printf("[NODE] ACK COMPLETE survey=%016llX gen=%lu epoch=%lu records=%u\n",(unsigned long long)snapshotId,(unsigned long)snapshotGeneration,(unsigned long)snapshotEpoch,snapshotTotal);
   snapshotId=0;snapshotNext=0;return;
  }
  if(a.next<snapshotNext)Serial.printf("[NODE] UPLOAD RESTART survey=%016llX from=%u\n",(unsigned long long)snapshotId,snapshotNext);
  snapshotNext=a.next;
  Serial.printf("[NODE] ACK PAGE survey=%016llX next=%u/%u\n",(unsigned long long)snapshotId,snapshotNext,snapshotTotal);
 }
 if(snapshotId)Serial.printf("[NODE] UPLOAD PENDING survey=%016llX next=%u/%u\n",(unsigned long long)snapshotId,snapshotNext,snapshotTotal);
}
static bool getJob(){
 scanner->clearResults();auto results=scanner->getResults(1200,false);
 NimBLEAddress peer;uint64_t bridge=0;bool ambiguous=false;
 for(unsigned i=0;i<(unsigned)results.getCount();++i){
  const auto* d=results.getDevice(i);Advert m;
  if(!gridAdvert(d,m)||!advertValid(m)||m.id==nodeId||(pinnedBridge&&m.id!=pinnedBridge))continue;
  if(bridge&&m.id!=bridge){ambiguous=true;break;}
  bridge=m.id;peer=d->getAddress();
 }
 scanner->clearResults();
 if(ambiguous||!bridge){Serial.println(ambiguous?"[NODE] MULTIPLE BRIDGES":"[NODE] BRIDGE NOT FOUND");return false;}
 expireRole();
 if(!client->connect(peer)){Serial.println("[NODE] CONNECT FAILED");return false;}
 bool ok=false;
 do{
  auto* svc=client->getService(SERVICE);if(!svc)break;
  auto* cc=svc->getCharacteristic(CHALLENGE);auto* rq=svc->getCharacteristic(JOB_REQUEST);auto* rp=svc->getCharacteristic(JOB_REPLY);
  if(!cc||!rq||!rp)break;
  ChallengeValue c;if(!Gatt::readExact(cc,c)||!c.session||!c.challenge)break;
  JobRequest q;q.capabilities=CAPS;q.claimedRole=lease.role;q.claimedGeneration=lease.generation;q.claimedEpoch=lease.epoch;
  q.bridge=bridge;q.node=nodeId;q.session=c.session;q.challenge=c.challenge;q.nonce=random64();
  if(!GridV2Mac::sign(q,ARRAY_KEY_READY))break;
  const uint32_t started=millis();   // lease runs from before the write: never outlives the bridge's view
  if(!rq->writeValue((const uint8_t*)&q,sizeof(q),true))break;
  JobReply r;if(!Gatt::readExact(rp,r)||!GridV2Mac::verify(r,ARRAY_KEY_READY)||!jobReplyValid(r,q))break;
  if(r.status==Assigned&&GridLease::due(millis(),started+r.leaseMs))break;
  pinnedBridge=bridge;
  const uint8_t old=lease.role;const uint32_t oldGeneration=lease.generation,oldEpoch=lease.epoch;
  if(lease.apply(r,started)){dropSnapshot(r.status==Assigned||r.status==Standby?"assignment changed":statusName(r.status));}
  if(old!=lease.role||oldGeneration!=lease.generation)stopRadio();
  if(lease.active(millis()))uploadSurvey(svc,q);
  surveyPending=lease.active(millis())&&!snapshotId&&!wifiScanning;
  const bool changed=old!=lease.role||oldGeneration!=lease.generation||oldEpoch!=lease.epoch;
  Serial.printf("[NODE] %s status=%s role=%s gen=%lu epoch=%lu profile=%s lease_ms=%lu bridge=%016llX\n",changed?"ASSIGNED":"RENEW",
   statusName(r.status),roleName(lease.role),(unsigned long)lease.generation,(unsigned long)lease.epoch,profileName(lease.profile),(unsigned long)r.leaseMs,(unsigned long long)bridge);
  ok=true;
 }while(false);
 if(client->isConnected())client->disconnect();
 expireRole();
 if(!ok)Serial.println("[NODE] JOB EXCHANGE FAILED");
 return ok;
}
static void finishWifi(int n){
 wifiScanning=false;
 const uint32_t elapsed=millis()-scanStarted;
 if(n<0){Serial.printf("[NODE] WIFI SCAN FAILED status=%d\n",n);stopRadio();pace.renewNow(millis());return;}
 const uint8_t role=scanRole;
 unsigned count=0,a=0,b=0,other=0;
 uint8_t seen[SURVEY_CAP][6];bool truncated=false;
 for(int i=0;i<n;++i){
  if(!scanCurrent()){WiFi.scanDelete();stopRadio();return;}
  const uint8_t* mac=WiFi.BSSID(i);const int ch=WiFi.channel(i);
  if(!mac||ch<1||ch>177)continue;
  bool nonzero=false;for(unsigned j=0;j<6;++j)nonzero|=mac[j]!=0;
  if(!nonzero||(mac[0]&1))continue;
  if((role==GS::Wifi2G&&ch>14)||(role==GS::Wifi5G&&ch<=14)){++other;continue;}
  bool duplicate=false;for(unsigned j=0;j<count;++j)if(!memcmp(seen[j],mac,6)){duplicate=true;break;}
  if(duplicate)continue;
  if(count==SURVEY_CAP){truncated=true;continue;}
  GridRecords::Wifi record;memcpy(record.bssid,mac,6);record.channel=ch;
  record.rssi=(int8_t)constrain(WiFi.RSSI(i),-127,0);
  const String ssid=WiFi.SSID(i);snprintf(record.ssid,sizeof(record.ssid),"%s",ssid.c_str());
  uint8_t slot[GridV2::RECORD_BYTES]={};memcpy(slot,&record,sizeof(record));
  if(!GridRecords::valid(role,slot))continue;   // same rule the bridge applies
  memcpy(snapshot[count],slot,GridV2::RECORD_BYTES);
  memcpy(seen[count++],mac,6);if(ch<=14)++a;else ++b;
 }
 WiFi.scanDelete();
 if(!scanCurrent())return;
 freeze(count,0,truncated,elapsed);
 Serial.printf("[NODE] RF COMPLETE role=%s gen=%lu epoch=%lu survey=%lu records=%u 2G=%u 5G=%u off_band=%u truncated=%u scan_ms=%lu\n",
  roleName(role),(unsigned long)scanGeneration,(unsigned long)scanEpoch,(unsigned long)++survey,count,a,b,other,(unsigned)truncated,(unsigned long)elapsed);
}
static int hexDigit(char c){
 if(c>='0'&&c<='9')return c-'0';if(c>='a'&&c<='f')return c-'a'+10;
 if(c>='A'&&c<='F')return c-'A'+10;return -1;
}
static bool parseUUID(const std::string& s,uint8_t* out){
 unsigned n=0;int hi=-1;
 for(char c:s){if(c=='-')continue;int v=hexDigit(c);if(v<0)return false;
  if(hi<0)hi=v;else{if(n>=16)return false;out[n++]=(uint8_t)((hi<<4)|v);hi=-1;}}
 return n==16&&hi<0;
}
static void startSurvey(){
 surveyPending=false;
 if(snapshotId)return;
 const uint32_t need=lease.role==GS::Ble?BLE_BUDGET_MS:WIFI_BUDGET_MS;
 if(!budget(need)){pace.renewNow(millis());return;}
 if(!configureRadio()){pace.nextExchange=millis()+500;return;}
 if(!budget(need)){pace.renewNow(millis());return;}
 // Tag with the assignment in force at scan start.
 scanRole=lease.role;scanGeneration=lease.generation;scanEpoch=lease.epoch;
 scanStarted=millis();pace.surveyStarted(scanStarted,esp_random());
 if(scanRole==GS::Ble){
  scanner->clearResults();scanner->setMaxResults(SURVEY_CAP);
  auto results=scanner->getResults(BLE_SCAN_MS,false);
  const uint32_t elapsed=millis()-scanStarted;
  const unsigned raw=results.getCount();unsigned count=0,filtered=0;int strongest=-127;
  for(unsigned i=0;i<raw;++i){
   const auto* d=results.getDevice(i);if(!d)continue;
   Advert m;if(gridAdvert(d,m)){++filtered;continue;}
   GridRecords::BleRec record;const auto addr=d->getAddress();
   memcpy(record.address,addr.getBase()->val,6);record.addressType=addr.getType();
   record.rssi=(int8_t)constrain(d->getRSSI(),-127,0);
   const auto nm=d->getName();memcpy(record.name,nm.data(),min((size_t)24,nm.size()));
   if(d->haveManufacturerData()){
    const auto data=d->getManufacturerData();
    if(data.size()>=2){record.flags|=GridRecords::HasManufacturer;record.manufacturer=(uint8_t)data[0]|((uint16_t)(uint8_t)data[1]<<8);}
   }
   if(d->haveServiceUUID()){
    auto uuid=d->getServiceUUID();uuid.to128();
    if(parseUUID(uuid.toString(),record.service))record.flags|=GridRecords::HasService;
    else memset(record.service,0,sizeof(record.service));
   }
   uint8_t slot[GridV2::RECORD_BYTES];memcpy(slot,&record,sizeof(record));
   if(!GridRecords::valid(GS::Ble,slot))continue;
   bool duplicate=false;for(unsigned j=0;j<count;++j)if(GridRecords::sameKey(GS::Ble,snapshot[j],slot)){duplicate=true;break;}
   if(duplicate||count>=SURVEY_CAP)continue;
   memcpy(snapshot[count++],slot,GridV2::RECORD_BYTES);if(record.rssi>strongest)strongest=record.rssi;
  }
  scanner->clearResults();scanner->setMaxResults(64);
  if(scanCurrent()){freeze(count,filtered,raw>=SURVEY_CAP,elapsed);Serial.printf("[NODE] RF COMPLETE role=%s gen=%lu epoch=%lu survey=%lu records=%u filtered=%u strongest=%d capacity_reached=%u scan_ms=%lu\n",
   roleName(scanRole),(unsigned long)scanGeneration,(unsigned long)scanEpoch,(unsigned long)++survey,count,filtered,strongest,(unsigned)(raw>=SURVEY_CAP),(unsigned long)elapsed);}
 }else{
  int n=WiFi.scanNetworks(true,true,true,150,0);
  if(n==WIFI_SCAN_RUNNING)wifiScanning=true;
  else finishWifi(n);
 }
}
void setup(){
 Serial.begin(115200);nodeId=ESP.getEfuseMac();
#if ARDUINO_USB_MODE && ARDUINO_USB_CDC_ON_BOOT
 // Serial is the C5's USB Serial/JTAG (HWCDC). After a host has read the port
 // once, a host that stops reading (port enumerated but closed) makes every
 // write block up to 20 x tx timeout (~2 s at the 100 ms default), stalling the
 // loop past lease renewals (P5.2F F7 bench finding). Never wait for the host:
 // unread log bytes are dropped instead.
 Serial.setTxTimeoutMs(0);
#endif
 if(!ARRAY_KEY_READY||!NimBLEDevice::init("GRID-NODE")){Serial.println("[NODE] INIT FAILED");return;}
 NimBLEDevice::setMTU(247);client=NimBLEDevice::createClient();scanner=NimBLEDevice::getScan();
 if(!client||!scanner)return;
 client->setConnectTimeout(3000);scanner->setActiveScan(false);scanner->setInterval(100);scanner->setWindow(100);scanner->setMaxResults(64);
 pace.nextExchange=millis()+esp_random()%1000;running=true;
 Serial.printf("[NODE] GRID-NODE v2 P5.2F / ID=%016llX / caps=%u / STANDBY\n",(unsigned long long)nodeId,CAPS);
}
void loop(){
 if(!running){delay(1000);return;}
 expireRole();
 if(snapshotId&&(uint32_t)(millis()-snapshotAt)>=RETAIN_MS)dropSnapshot("retention expired");
 if(wifiScanning){
  if(!budget(200)||!scanCurrent()||(uint32_t)(millis()-scanStarted)>=WIFI_LIMIT_MS){
   Serial.println("[NODE] WIFI SCAN ABORT / TIME BUDGET");stopRadio();pace.renewNow(millis());
  }else{
   const int n=WiFi.scanComplete();if(n!=WIFI_SCAN_RUNNING)finishWifi(n);
  }
  delay(20);return;
 }
 if(pace.exchangeDue(millis())){
  const bool ok=getJob();expireRole();
  pace.exchanged(ok,lease,snapshotId!=0,millis(),esp_random());
 }
 if(surveyPending&&lease.active(millis())&&pace.surveyDue(millis()))startSurvey();
 expireRole();delay(20);
}
