// GRID_NODE: phase 3, lease-gated passive RF surveys and delivery.
#include "survey_upload.h"
#include <WiFi.h>
#include <esp_wifi.h>
using namespace GridJobs;
static NimBLEClient* client=nullptr;
static NimBLEScan* scanner=nullptr;
static uint64_t nodeId=0,pinnedBridge=0;
static uint8_t role=STANDBY;
static uint32_t deadline=0,nextAttempt=0;
static bool running=false;
static bool surveyPending=false,wifiScanning=false,wifiOn=false;
static uint8_t radioRole=STANDBY;
static uint32_t scanStarted=0,survey=0;
static constexpr uint32_t WIFI_BUDGET_MS=6500, BLE_BUDGET_MS=4000;
static constexpr uint32_t WIFI_LIMIT_MS=6000, BLE_SCAN_MS=3000;
static constexpr unsigned SURVEY_CAP=GRID_CAP;
static uint8_t snapshot[GRID_CAP][GRID_RECORD_BYTES];
static uint64_t snapshotId=0;
static uint32_t snapshotAt=0,snapshotScanMs=0;
static uint16_t snapshotTotal=0,snapshotNext=0,snapshotFiltered=0;
static uint8_t snapshotRole=STANDBY,snapshotTruncated=0;
static void dropSnapshot(const char* why){
 if(snapshotId)Serial.printf("[NODE] SURVEY DROP reason=%s survey=%016llX next=%u/%u\n",why,(unsigned long long)snapshotId,snapshotNext,snapshotTotal);
 snapshotId=0;snapshotNext=0;
}
static void freeze(unsigned count,unsigned filtered,bool truncated,uint32_t ms){
 snapshotId=jobRandom();snapshotAt=millis();snapshotScanMs=ms;snapshotTotal=count;
 snapshotNext=0;snapshotFiltered=filtered;snapshotRole=role;snapshotTruncated=truncated;
}
static bool budget(uint32_t ms){
 return role!=STANDBY && (int32_t)(deadline-millis())>(int32_t)ms;
}
static void stopRadio(){
 if(wifiScanning){esp_wifi_scan_stop();WiFi.scanDelete();wifiScanning=false;}
 if(wifiOn){WiFi.mode(WIFI_OFF);wifiOn=false;}
 radioRole=STANDBY;surveyPending=false;
}
static bool configureRadio(){
 if(radioRole==role)return true;
 if(wifiScanning||wifiOn)stopRadio();
 if(role==BLE_SCAN){radioRole=role;return true;}
 if(role!=WIFI_2G&&role!=WIFI_5G)return false;
 WiFi.persistent(false);
 if(!WiFi.mode(WIFI_STA)){Serial.println("[NODE] WIFI MODE FAILED");return false;}
 wifiOn=true;
 WiFi.setAutoReconnect(false);WiFi.disconnect(false,false);
 auto band=role==WIFI_2G?WIFI_BAND_MODE_2G_ONLY:WIFI_BAND_MODE_5G_ONLY;
 if(esp_wifi_set_band_mode(band)!=ESP_OK){
  Serial.println("[NODE] BAND CONFIG FAILED");stopRadio();return false;
 }
 radioRole=role;return true;
}
static void expireRole(){
 if(role!=STANDBY&&due(millis(),deadline)){
  Serial.printf("[NODE] LEASE EXPIRED role=%s -> STANDBY\n",name(role));stopRadio();dropSnapshot("lease expired");role=STANDBY;
 }
}
// Bound work per connection; a partial upload resumes after the next job renewal.
static void uploadSurvey(NimBLERemoteService* svc,const JobRequest& q){
 if(!snapshotId)return;
 if(snapshotRole!=role){dropSnapshot("role changed");return;}
 if((uint32_t)(millis()-snapshotAt)>=GRID_RETAIN_MS){dropSnapshot("retention expired");return;}
 auto* up=svc->getCharacteristic(SURVEY_UPLOAD);auto* ack=svc->getCharacteristic(SURVEY_ACK);
 if(!up||!ack){Serial.println("[NODE] P3 upload service unavailable");return;}
 for(unsigned attempt=0;attempt<4&&client->isConnected()&&budget(2500);++attempt){
  SurveyUpload p;p.role=role;p.node=nodeId;p.session=q.session;p.jobNonce=q.nonce;
  p.survey=snapshotId;p.nonce=jobRandom();p.total=snapshotTotal;p.offset=snapshotNext;
  p.filtered=snapshotFiltered;p.scanMs=snapshotScanMs;p.truncated=snapshotTruncated;
  p.count=min((unsigned)GRID_PAGE,(unsigned)(p.total-p.offset));
  for(unsigned i=0;i<p.count;++i)memcpy(p.data[i],snapshot[p.offset+i],GRID_RECORD_BYTES);
  if(!dualSurveySign(p)||!up->writeValue((const uint8_t*)&p,sizeof(p),true))break;
  auto bytes=ack->readValue();SurveyAck a;
  if(bytes.size()!=sizeof(a))break;
  memcpy(&a,bytes.data(),sizeof(a));
  if(!dualSurveyVerify(a)||a.magic!=0xd2||a.version!=1||a.role!=role||a.node!=nodeId||
     a.session!=q.session||a.jobNonce!=q.nonce||a.survey!=snapshotId||a.nonce!=p.nonce||
     a.total!=snapshotTotal||a.next>a.total||a.complete>1||
     (bool)a.complete!=(a.next==a.total))break;
  snapshotNext=a.next;
  if(a.complete){
   Serial.printf("[NODE] ACK COMPLETE survey=%016llX records=%u\n",(unsigned long long)snapshotId,snapshotTotal);
   snapshotId=0;snapshotNext=0;return;
  }
  Serial.printf("[NODE] ACK PAGE survey=%016llX next=%u/%u\n",(unsigned long long)snapshotId,snapshotNext,snapshotTotal);
 }
 if(snapshotId)Serial.printf("[NODE] UPLOAD PENDING survey=%016llX next=%u/%u\n",(unsigned long long)snapshotId,snapshotNext,snapshotTotal);
}
static bool getJob(){
 scanner->clearResults();auto results=scanner->getResults(1200,false);
 NimBLEAddress peer;uint64_t bridge=0;bool ambiguous=false;
 for(unsigned i=0;i<(unsigned)results.getCount();++i){
  const auto* d=results.getDevice(i);ArrayMsg m;
  if(!d||!decode(d,m)||m.kind!=JOB_BRIDGE_KIND||m.id==nodeId||(pinnedBridge&&m.id!=pinnedBridge))continue;
  if(bridge&&m.id!=bridge){ambiguous=true;break;}
  bridge=m.id;peer=d->getAddress();
 }
 scanner->clearResults();
 if(ambiguous||!bridge){Serial.println(ambiguous?"[NODE] MULTIPLE BRIDGES":"[NODE] BRIDGE NOT FOUND");return false;}
 expireRole();
 if(!client->connect(peer)){Serial.println("[NODE] CONNECT FAILED");return false;}
 bool ok=false;
 do{
  auto* svc=client->getService(JOB_SERVICE);if(!svc)break;
  auto* cc=svc->getCharacteristic(JOB_CHALLENGE);auto* rq=svc->getCharacteristic(JOB_REQUEST);auto* rp=svc->getCharacteristic(JOB_REPLY);
  if(!cc||!rq||!rp)break;
  JobChallenge c;auto cv=cc->readValue();if(cv.size()!=sizeof(c))break;
  memcpy(&c,cv.data(),sizeof(c));if(!c.session||!c.challenge)break;
  JobRequest q;q.bridge=bridge;q.node=nodeId;q.session=c.session;q.challenge=c.challenge;q.nonce=jobRandom();
  if(!dualSurveySign(q))break;
  const uint32_t started=millis();
  if(!rq->writeValue((const uint8_t*)&q,sizeof(q),true))break;
  JobReply r;auto rv=rp->readValue();if(rv.size()!=sizeof(r))break;memcpy(&r,rv.data(),sizeof(r));
  if(!dualSurveyVerify(r)||r.magic!=0xc2||r.version!=1||r.bridge!=bridge||r.node!=nodeId||r.session!=q.session||r.challenge!=q.challenge||r.nonce!=q.nonce)break;
  if(r.status==1){if(r.role<WIFI_2G||r.role>BLE_SCAN||r.leaseMs!=NODE_LEASE_MS||due(millis(),started+r.leaseMs))break;}
  else if(r.status>2||r.role!=STANDBY||r.leaseMs)break;
  pinnedBridge=bridge;uint8_t old=role;
  if(old!=r.role){stopRadio();dropSnapshot("role changed");}
  role=r.role;deadline=started+r.leaseMs;
  if(role!=STANDBY)uploadSurvey(svc,q);
  surveyPending=role!=STANDBY&&!snapshotId;
  Serial.printf("[NODE] %s role=%s status=%u lease_ms=%lu bridge=%016llX\n",old!=role?"ASSIGNED":"RENEW",name(role),r.status,(unsigned long)r.leaseMs,(unsigned long long)bridge);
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
 if(n<0){Serial.printf("[NODE] WIFI SCAN FAILED status=%d\n",n);stopRadio();nextAttempt=millis();return;}
 unsigned count=0,a=0,b=0,other=0;
 uint8_t seen[SURVEY_CAP][6];bool truncated=false;
 for(int i=0;i<n;++i){
  if(!budget(0)){WiFi.scanDelete();stopRadio();return;}
  const uint8_t* mac=WiFi.BSSID(i);const int ch=WiFi.channel(i);
  if(!mac||ch<1||ch>177)continue;
  bool nonzero=false;for(unsigned j=0;j<6;++j)nonzero|=mac[j]!=0;
  if(!nonzero||(mac[0]&1))continue;
  if((role==WIFI_2G&&ch>14)||(role==WIFI_5G&&ch<=14)){++other;continue;}
  bool duplicate=false;for(unsigned j=0;j<count;++j)if(!memcmp(seen[j],mac,6)){duplicate=true;break;}
  if(duplicate)continue;
  if(count==SURVEY_CAP){truncated=true;continue;}
  DualAP record;memcpy(record.bssid,mac,6);record.channel=ch;
  record.rssi=(int8_t)constrain(WiFi.RSSI(i),-127,0);
  const String ssid=WiFi.SSID(i);snprintf(record.ssid,sizeof(record.ssid),"%s",ssid.c_str());
  if(!dualAPValid(record))continue;
  memset(snapshot[count],0,GRID_RECORD_BYTES);memcpy(snapshot[count],&record,sizeof(record));
  memcpy(seen[count++],mac,6);if(ch<=14)++a;else ++b;
 }
 WiFi.scanDelete();
 if(!budget(0))return;
 freeze(count,0,truncated,elapsed);
 Serial.printf("[NODE] RF COMPLETE role=%s survey=%lu records=%u 2G=%u 5G=%u off_band=%u truncated=%u scan_ms=%lu\n",
  name(role),(unsigned long)++survey,count,a,b,other,(unsigned)truncated,(unsigned long)elapsed);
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
 const uint32_t need=role==BLE_SCAN?BLE_BUDGET_MS:WIFI_BUDGET_MS;
 if(!budget(need)){nextAttempt=millis();return;}
 if(!configureRadio()){nextAttempt=millis()+500;return;}
 if(!budget(need)){nextAttempt=millis();return;}
 scanStarted=millis();
 if(role==BLE_SCAN){
  scanner->clearResults();scanner->setMaxResults(SURVEY_CAP);
  auto results=scanner->getResults(BLE_SCAN_MS,false);
  const uint32_t elapsed=millis()-scanStarted;
  const unsigned raw=results.getCount();unsigned count=0,filtered=0;int strongest=-127;
  for(unsigned i=0;i<raw;++i){
   const auto* d=results.getDevice(i);if(!d)continue;
   ArrayMsg m;if(decode(d,m)){++filtered;continue;}
   GridBleRecord record;const auto addr=d->getAddress();
   memcpy(record.address,addr.getBase()->val,6);record.addressType=addr.getType();
   record.rssi=(int8_t)constrain(d->getRSSI(),-127,0);
   const auto nm=d->getName();memcpy(record.name,nm.data(),min((size_t)24,nm.size()));
   if(d->haveManufacturerData()){
    const auto data=d->getManufacturerData();
    if(data.size()>=2){record.flags|=1;record.manufacturer=(uint8_t)data[0]|((uint16_t)(uint8_t)data[1]<<8);}
   }
   if(d->haveServiceUUID()){
    auto uuid=d->getServiceUUID();uuid.to128();
    if(parseUUID(uuid.toString(),record.service))record.flags|=2;
    else memset(record.service,0,sizeof(record.service));
   }
   if(!gridBleValid(record))continue;
   bool duplicate=false;for(unsigned j=0;j<count;++j){GridBleRecord old;memcpy(&old,snapshot[j],sizeof(old));if(gridBleSame(old,record)){duplicate=true;break;}}
   if(duplicate||count>=GRID_CAP)continue;
   memcpy(snapshot[count++],&record,sizeof(record));if(record.rssi>strongest)strongest=record.rssi;
  }
  scanner->clearResults();scanner->setMaxResults(64);
  if(budget(0)){freeze(count,filtered,raw>=SURVEY_CAP,elapsed);Serial.printf("[NODE] RF COMPLETE role=%s survey=%lu records=%u filtered=%u strongest=%d capacity_reached=%u scan_ms=%lu\n",
   name(role),(unsigned long)++survey,count,filtered,strongest,(unsigned)(raw>=SURVEY_CAP),(unsigned long)elapsed);}
 }else{
  int n=WiFi.scanNetworks(true,true,true,150,0);
  if(n==WIFI_SCAN_RUNNING)wifiScanning=true;
  else finishWifi(n);
 }
}
void setup(){
 Serial.begin(115200);nodeId=ESP.getEfuseMac();
 if(!ARRAY_KEY_READY||!NimBLEDevice::init("GRID-NODE")){Serial.println("[NODE] INIT FAILED");return;}
 NimBLEDevice::setMTU(247);client=NimBLEDevice::createClient();scanner=NimBLEDevice::getScan();
 if(!client||!scanner)return;
 client->setConnectTimeout(3000);scanner->setActiveScan(false);scanner->setInterval(100);scanner->setWindow(100);scanner->setMaxResults(64);
 nextAttempt=millis()+esp_random()%1000;running=true;
 Serial.printf("[NODE] SURVEY P3 / ID=%016llX / STANDBY\n",(unsigned long long)nodeId);
}
void loop(){
 if(!running){delay(1000);return;}
 expireRole();
 if(snapshotId&&(uint32_t)(millis()-snapshotAt)>=GRID_RETAIN_MS)dropSnapshot("retention expired");
 if(wifiScanning){
  if(!budget(200)||(uint32_t)(millis()-scanStarted)>=WIFI_LIMIT_MS){
   Serial.println("[NODE] WIFI SCAN ABORT / TIME BUDGET");stopRadio();nextAttempt=millis();
  }else{
   const int n=WiFi.scanComplete();if(n!=WIFI_SCAN_RUNNING)finishWifi(n);
  }
  delay(20);return;
 }
 if(due(millis(),nextAttempt)){
  bool ok=getJob();expireRole();nextAttempt=millis()+(ok?2500:900)+esp_random()%1200;
 }
 if(surveyPending&&role!=STANDBY)startSurvey();
 expireRole();delay(20);
}
