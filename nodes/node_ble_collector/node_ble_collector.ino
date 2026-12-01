// GRID RUNNER - passive BLE survey and authenticated GATT reporting.
#include <Arduino.h>
#include <Preferences.h>
#include <NimBLEDevice.h>
#include "ble_gatt.h"

static constexpr uint32_t SCAN_MS=3000, OFFER_MS=8000;
static NimBLEScan* scanner=nullptr;
static NimBLEAdvertising* adv=nullptr;
static NimBLEServer* server=nullptr;
static NimBLECharacteristic* reply=nullptr;
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
static ArrayMsg report;
static uint64_t nodeId=0;
static uint32_t epoch=0, snapshotEnd=0, snapshotDuration=0, offerUntil=0;
static uint16_t snapshotSeq=0,snapshotCount=0,snapshotFiltered=0;
static bool running=false, offering=false, snapshotTruncated=false;
static BleRecord snapshot[BLE_MAX_RECORDS], work[BLE_MAX_RECORDS];

class RequestHandler:public NimBLECharacteristicCallbacks {
 void onWrite(NimBLECharacteristic* c,NimBLEConnInfo&) override {
  const auto value=c->getValue();
  const uint8_t invalid=0;reply->setValue(&invalid,1);
  DualRequest req;
  if(value.size()!=sizeof(req))return;
  memcpy(&req,value.data(),sizeof(req));
  if(req.magic!=0xb1||req.version!=1||(req.epoch&&req.epoch!=epoch)||
     !req.nonce||req.node!=nodeId||req.offset%BLE_PAGE_RECORDS||!dualSurveyVerify(req)){
   Serial.println("[BLE] REJECT request validation");return;
  }
  BlePage page;
  portENTER_CRITICAL(&mux);
  const bool match=snapshotSeq&&req.seq==snapshotSeq&&req.offset<=snapshotCount;
  if(match){
   page.epoch=epoch;page.seq=snapshotSeq;page.node=nodeId;page.nonce=req.nonce;
   page.ageMs=millis()-snapshotEnd;page.durationMs=snapshotDuration;
   page.total=snapshotCount;page.offset=req.offset;page.filtered=snapshotFiltered;
   page.truncated=snapshotTruncated;
   page.count=min((unsigned)BLE_PAGE_RECORDS,(unsigned)(snapshotCount-req.offset));
   for(unsigned i=0;i<page.count;++i)page.records[i]=snapshot[req.offset+i];
  }
  portEXIT_CRITICAL(&mux);
  if(!match){Serial.printf("[BLE] REJECT snapshot requested=%u\n",(unsigned)req.seq);return;}
  if(dualSurveySign(page))reply->setValue(reinterpret_cast<const uint8_t*>(&page),sizeof(page));
 }
} requestHandler;
class ServerHandler:public NimBLEServerCallbacks {
 void onDisconnect(NimBLEServer*,NimBLEConnInfo&,int) override {
  const uint8_t invalid=0;if(reply)reply->setValue(&invalid,1);
 }
} serverHandler;

static int hexDigit(char c){
 if(c>='0'&&c<='9')return c-'0';
 if(c>='a'&&c<='f')return c-'a'+10;
 if(c>='A'&&c<='F')return c-'A'+10;
 return -1;
}
static bool parseUUID(const std::string& s,uint8_t* out){
 unsigned n=0;int hi=-1;
 for(char c:s){
  if(c=='-')continue;
  int v=hexDigit(c);if(v<0)return false;
  if(hi<0)hi=v;else{if(n>=16)return false;out[n++]=(uint8_t)((hi<<4)|v);hi=-1;}
 }
 return n==16&&hi<0;
}
static void collect(){
 const uint32_t start=millis();
 auto results=scanner->getResults(SCAN_MS,false);
 const uint32_t duration=millis()-start;
 const unsigned raw=results.getCount();
 unsigned count=0,filtered=0;
 bool truncated=raw>=BLE_MAX_RECORDS;
 int strongest=-127;
 for(unsigned i=0;i<raw;++i){
  const auto* d=results.getDevice(i);if(!d)continue;
  ArrayMsg internal;
  if(decode(d,internal)){++filtered;continue;}
  BleRecord r;
  const auto addr=d->getAddress();
  memcpy(r.address,addr.getBase()->val,6);r.addressType=addr.getType();
  r.rssi=(int8_t)constrain(d->getRSSI(),-127,0);
  const auto name=d->getName();
  memcpy(r.name,name.data(),min((size_t)24,name.size()));
  if(d->haveManufacturerData()){
   const auto data=d->getManufacturerData();
   if(data.size()>=2){r.flags|=1;r.manufacturer=(uint8_t)data[0]|((uint16_t)(uint8_t)data[1]<<8);}
  }
  if(d->haveServiceUUID()){
   auto uuid=d->getServiceUUID();uuid.to128();
   if(parseUUID(uuid.toString(),r.service))r.flags|=2;
   else memset(r.service,0,sizeof(r.service));
  }
  if(!bleRecordValid(r))continue;
  bool dup=false;for(unsigned j=0;j<count;++j)if(bleSameAddress(work[j],r)){dup=true;break;}
  if(dup)continue;
  if(count>=BLE_MAX_RECORDS){truncated=true;continue;}
  work[count++]=r;if(r.rssi>strongest)strongest=r.rssi;
 }
 scanner->clearResults();
 // A late connection must finish before replacing the previous snapshot.
 while(server->getConnectedCount())delay(20);
 if(++report.seq==0)++report.seq;
 report.count=count;
 portENTER_CRITICAL(&mux);
 snapshotSeq=report.seq;snapshotCount=count;snapshotFiltered=filtered;
 snapshotEnd=millis();snapshotDuration=duration;snapshotTruncated=truncated;
 memcpy(snapshot,work,count*sizeof(BleRecord));
 portEXIT_CRITICAL(&mux);
 if(!sendMsg(adv,report)){Serial.println("[BLE] advertise failed");delay(1000);return;}
 offering=true;offerUntil=millis()+OFFER_MS;
 Serial.printf("[BLE] survey=%u devices=%u filtered=%u raw=%u strongest=%d capacity_reached=%u duration=%lu ms\n",
  report.seq,count,filtered,raw,strongest,(unsigned)truncated,(unsigned long)duration);
}
void setup(){
 Serial.begin(115200);nodeId=ESP.getEfuseMac();
 if(!ARRAY_KEY_READY){Serial.println("[BLE] Missing local pairing key");return;}
 Preferences prefs;if(!prefs.begin("blearray",false))return;
 epoch=prefs.getUInt("epoch",0)+1;
 if(!epoch||prefs.putUInt("epoch",epoch)!=sizeof(uint32_t)){prefs.end();return;}
 prefs.end();report.id=nodeId;report.kind=BLE_SURVEY_KIND;report.slot=3;report.seq=(uint16_t)(epoch*257u);
 if(!NimBLEDevice::init("GRID-BLE")){Serial.println("[BLE] INIT FAILED");return;}
 NimBLEDevice::setMTU(247);
 scanner=NimBLEDevice::getScan();if(!scanner)return;
 scanner->setActiveScan(false);scanner->setInterval(100);scanner->setWindow(100);scanner->setMaxResults(BLE_MAX_RECORDS);
 server=NimBLEDevice::createServer();if(!server)return;
 server->setCallbacks(&serverHandler,false);
 auto* service=server->createService(BLE_SURVEY_SERVICE);if(!service)return;
 auto* request=service->createCharacteristic(BLE_SURVEY_REQUEST,NIMBLE_PROPERTY::WRITE,sizeof(DualRequest));
 reply=service->createCharacteristic(BLE_SURVEY_REPLY,NIMBLE_PROPERTY::READ,sizeof(BlePage));
 if(!request||!reply)return;
 request->setCallbacks(&requestHandler);const uint8_t invalid=0;reply->setValue(&invalid,1);
 service->start();server->start();server->advertiseOnDisconnect(false);
 adv=NimBLEDevice::getAdvertising();if(!adv)return;
 adv->setConnectableMode(BLE_GAP_CONN_MODE_UND);adv->setMinInterval(320);adv->setMaxInterval(480);
 running=true;
 Serial.printf("[BLE] GATT BENCH / PASSIVE / NODE=%012llX / PAGE=%u\n",(unsigned long long)nodeId,(unsigned)sizeof(BlePage));
}
void loop(){
 if(!running){delay(1000);return;}
 if(offering){
  if(server->getConnectedCount()){delay(20);return;}
  if((int32_t)(millis()-offerUntil)<0){
   if(!adv->isAdvertising())adv->start();
   delay(20);return;
  }
  adv->stop();
  if(server->getConnectedCount()){delay(20);return;}
  offering=false;
 }
 collect();
 delay(20);
}