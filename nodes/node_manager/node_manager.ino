#include "ble_gatt.h"
#include <esp_random.h>
static NimBLEClient* client=nullptr;
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
static ArrayMsg pending;
static NimBLEAddress peer;
static bool ready=false,running=false;
static constexpr unsigned MAX_NODES=16;
struct NodeState {
 uint64_t id=0;
 uint16_t lastSeq=0;
};
static NodeState nodeState[MAX_NODES];
static unsigned nodeCount=0;

static int findNode(uint64_t id){
 for(unsigned i=0;i<nodeCount;++i){
  if(nodeState[i].id==id)return (int)i;
 }
 if(nodeCount>=MAX_NODES)return -1;
 nodeState[nodeCount].id=id;
 return (int)nodeCount++;
}

static DualAP records[DUAL_MAX_AP];
class Receiver:public NimBLEScanCallbacks{
 void onResult(const NimBLEAdvertisedDevice* d) override{
  ArrayMsg m;if(!decode(d,m)||(m.kind!=11&&m.kind!=BLE_SURVEY_KIND)||!m.seq||m.count>(m.kind==BLE_SURVEY_KIND?BLE_MAX_RECORDS:DUAL_MAX_AP))return;
  portENTER_CRITICAL(&mux);
  const int slot=ready?-1:findNode(m.id);
  if(slot>=0&&m.seq!=nodeState[slot].lastSeq){
   pending=m;peer=d->getAddress();ready=true;
  }
  portEXIT_CRITICAL(&mux);
 }
} receiver;
static bool fetch(const ArrayMsg& m,const NimBLEAddress& address){
 const uint32_t start=millis();
 if(!client->connect(address)){Serial.println("[MANAGER] connect failed");return false;}
 bool ok=false;uint16_t received=0;uint32_t epoch=0;bool truncated=false;uint32_t scanMs=0;
 do{
  auto* svc=client->getService(DUAL_SURVEY_SERVICE);if(!svc)break;
  auto* request=svc->getCharacteristic(DUAL_SURVEY_REQUEST);
  auto* reply=svc->getCharacteristic(DUAL_SURVEY_REPLY);
  if(!request||!reply)break;
  do{
   DualRequest req;req.node=m.id;req.epoch=epoch;req.seq=m.seq;req.offset=received;
   req.nonce=((uint64_t)esp_random()<<32)|esp_random();if(!req.nonce)req.nonce=1;
   if(!dualSurveySign(req)||!request->writeValue((const uint8_t*)&req,sizeof(req),true))break;
   auto value=reply->readValue();DualPage page;
   if(value.size()!=sizeof(page)){Serial.printf("[MANAGER] page size=%u expected=%u\n",(unsigned)value.size(),(unsigned)sizeof(page));break;}
   memcpy(&page,value.data(),sizeof(page));
   unsigned expected=min((unsigned)DUAL_PAGE_AP,(unsigned)(m.count-received));
   if(!dualSurveyVerify(page)||page.magic!=0xa2||page.version!=1||!page.epoch||(epoch&&page.epoch!=epoch)||page.seq!=m.seq||page.nonce!=req.nonce||page.offset!=received||page.total!=m.count||page.count!=expected){Serial.println("[MANAGER] page verification failed");break;}
   bool valid=true;for(unsigned i=0;i<page.count;++i)if(!dualAPValid(page.ap[i]))valid=false;
   if(!valid)break;
   epoch=page.epoch;scanMs=page.durationMs;truncated=page.truncated;
   for(unsigned i=0;i<page.count;++i)records[received+i]=page.ap[i];
   received+=page.count;
   Serial.printf("[MANAGER] page verified records=%u/%u\n",received,m.count);
   if(received==m.count){ok=true;break;}
  }while(client->isConnected());
 }while(false);
 if(client->isConnected())client->disconnect();
 if(ok){
  unsigned unique=0,a=0,b=0;
  for(unsigned i=0;i<received;++i){
   bool dup=false;for(unsigned j=0;j<i;++j)if(!memcmp(records[i].bssid,records[j].bssid,6)){dup=true;break;}
   if(!dup){++unique;if(records[i].channel<=14)++a;else ++b;}
  }
  Serial.printf("[MANAGER] COMPLETE node=%012llX survey=%u records=%u unique=%u 2G=%u 5G=%u truncated=%u scan_ms=%lu transfer_ms=%lu\n",(unsigned long long)m.id,m.seq,received,unique,a,b,truncated,(unsigned long)scanMs,(unsigned long)(millis()-start));
 }else Serial.printf("[MANAGER] incomplete survey=%u records=%u/%u\n",m.seq,received,m.count);
 return ok;
}
static BleRecord bleRecords[BLE_MAX_RECORDS];
static bool fetchBle(const ArrayMsg& m,const NimBLEAddress& address){
 const uint32_t start=millis();
 if(!client->connect(address)){Serial.println("[MANAGER] BLE connect failed");return false;}
 bool ok=false;uint16_t received=0,filtered=0;uint32_t epoch=0,scanMs=0;bool truncated=false;
 do{
  auto* svc=client->getService(BLE_SURVEY_SERVICE);if(!svc)break;
  auto* request=svc->getCharacteristic(BLE_SURVEY_REQUEST);
  auto* reply=svc->getCharacteristic(BLE_SURVEY_REPLY);if(!request||!reply)break;
  do{
   DualRequest req;req.magic=0xb1;req.node=m.id;req.epoch=epoch;req.seq=m.seq;req.offset=received;
   req.nonce=((uint64_t)esp_random()<<32)|esp_random();if(!req.nonce)req.nonce=1;
   if(!dualSurveySign(req)||!request->writeValue((const uint8_t*)&req,sizeof(req),true))break;
   auto value=reply->readValue();BlePage page;
   if(value.size()!=sizeof(page)){Serial.printf("[MANAGER] BLE page size=%u expected=%u\n",(unsigned)value.size(),(unsigned)sizeof(page));break;}
   memcpy(&page,value.data(),sizeof(page));
   const unsigned expected=min((unsigned)BLE_PAGE_RECORDS,(unsigned)(m.count-received));
   if(!dualSurveyVerify(page)||page.magic!=0xb2||page.version!=1||page.node!=m.id||!page.epoch||
      (epoch&&page.epoch!=epoch)||page.seq!=m.seq||page.nonce!=req.nonce||page.offset!=received||
      page.total!=m.count||page.count!=expected||page.truncated>1||
      (epoch&&(page.filtered!=filtered||page.durationMs!=scanMs||page.truncated!=truncated))){
    Serial.println("[MANAGER] BLE page verification failed");break;
   }
   bool valid=true;for(unsigned i=0;i<page.count;++i)if(!bleRecordValid(page.records[i]))valid=false;
   if(!valid){Serial.println("[MANAGER] BLE invalid record");break;}
   epoch=page.epoch;scanMs=page.durationMs;truncated=page.truncated;filtered=page.filtered;
   for(unsigned i=0;i<page.count;++i)bleRecords[received+i]=page.records[i];
   received+=page.count;
   Serial.printf("[MANAGER] BLE page verified records=%u/%u\n",received,m.count);
   if(received==m.count){ok=true;break;}
  }while(client->isConnected());
 }while(false);
 if(client->isConnected())client->disconnect();
 if(ok){
  unsigned unique=0,named=0,manufacturer=0,service=0;int strongest=-127;
  for(unsigned i=0;i<received;++i){
   const auto& r=bleRecords[i];bool dup=false;
   for(unsigned j=0;j<i;++j)if(bleSameAddress(bleRecords[j],r)){dup=true;break;}
   if(dup)continue;
   ++unique;named+=r.name[0]!=0;manufacturer+=(r.flags&1)!=0;service+=(r.flags&2)!=0;
   if(r.rssi>strongest)strongest=r.rssi;
  }
  Serial.printf("[MANAGER] BLE COMPLETE node=%012llX survey=%u records=%u unique=%u filtered=%u named=%u manufacturer=%u service=%u strongest=%d truncated=%u scan_ms=%lu transfer_ms=%lu\n",
   (unsigned long long)m.id,m.seq,received,unique,filtered,named,manufacturer,service,strongest,truncated,(unsigned long)scanMs,(unsigned long)(millis()-start));
 }else Serial.printf("[MANAGER] BLE incomplete node=%012llX survey=%u records=%u/%u\n",(unsigned long long)m.id,m.seq,received,m.count);
 return ok;
}
void setup(){
 Serial.begin(115200);
 if(!ARRAY_KEY_READY||!NimBLEDevice::init("GRID-MANAGER")){Serial.println("[MANAGER] INIT FAILED");return;}
 NimBLEDevice::setMTU(247);
 client=NimBLEDevice::createClient();if(!client)return;
 client->setConnectTimeout(5000);
 auto* scan=NimBLEDevice::getScan();scan->setScanCallbacks(&receiver,true);scan->setActiveScan(false);scan->setInterval(160);scan->setWindow(96);scan->setMaxResults(0);
 running=scan->start(0,false,true);
 Serial.println(running?"[MANAGER] GATT BENCH / WIFI+BLE / ONLINE":"[MANAGER] SCAN FAILED");
}
void loop(){
 if(!running){delay(1000);return;}
 ArrayMsg m;NimBLEAddress address;bool have;
 portENTER_CRITICAL(&mux);have=ready;if(have){m=pending;address=peer;}portEXIT_CRITICAL(&mux);
 if(have){
  auto* scan=NimBLEDevice::getScan();scan->stop();
  bool ok=(m.kind==BLE_SURVEY_KIND)?fetchBle(m,address):fetch(m,address);
  portENTER_CRITICAL(&mux);if(ok){
   const int slot=findNode(m.id);
   if(slot>=0)nodeState[slot].lastSeq=m.seq;
  }ready=false;portEXIT_CRITICAL(&mux);
  if(!ok)delay(1000);
  if(!scan->start(0,false,true))Serial.println("[MANAGER] scan restart failed");
 }
 delay(20);
}
