#include "array_gatt.h"
#include <esp_random.h>
static NimBLEClient* client=nullptr;
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
static ArrayMsg pending;
static NimBLEAddress peer;
static bool ready=false,running=false;
static uint64_t lastNode=0;
static uint16_t lastSeq=0;
static DualAP records[DUAL_MAX_AP];
class Receiver:public NimBLEScanCallbacks{
 void onResult(const NimBLEAdvertisedDevice* d) override{
  ArrayMsg m;if(!decode(d,m)||m.kind!=11||!m.seq||m.count>DUAL_MAX_AP)return;
  portENTER_CRITICAL(&mux);
  if(!ready&&(m.id!=lastNode||m.seq!=lastSeq)){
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
  Serial.printf("[MANAGER] COMPLETE survey=%u records=%u unique=%u 2G=%u 5G=%u truncated=%u scan_ms=%lu transfer_ms=%lu\n",m.seq,received,unique,a,b,truncated,(unsigned long)scanMs,(unsigned long)(millis()-start));
 }else Serial.printf("[MANAGER] incomplete survey=%u records=%u/%u\n",m.seq,received,m.count);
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
 Serial.println(running?"[MANAGER] GATT BENCH / ONLINE":"[MANAGER] SCAN FAILED");
}
void loop(){
 if(!running){delay(1000);return;}
 ArrayMsg m;NimBLEAddress address;bool have;
 portENTER_CRITICAL(&mux);have=ready;if(have){m=pending;address=peer;}portEXIT_CRITICAL(&mux);
 if(have){
  auto* scan=NimBLEDevice::getScan();scan->stop();
  bool ok=fetch(m,address);
  portENTER_CRITICAL(&mux);if(ok){lastNode=m.id;lastSeq=m.seq;}ready=false;portEXIT_CRITICAL(&mux);
  if(!ok)delay(1000);
  if(!scan->start(0,false,true))Serial.println("[MANAGER] scan restart failed");
 }
 delay(20);
}
