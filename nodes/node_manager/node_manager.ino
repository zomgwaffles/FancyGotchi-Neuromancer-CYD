#include "array_protocol.h"
static NimBLEAdvertising* adv=nullptr;
struct Node {
 uint64_t id=0;uint32_t seen=0;
 uint16_t count=0,seq=0,count24=0,bandSeq=0,received=0;
 uint8_t reported=0,mask=0;
 bool bandSeen=false;
 uint8_t records[RECORD_CAP][RECORD_BYTES]={};
};
static Node node;
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
static uint16_t sequence=0;
static uint32_t fragRaw=0,fragAuthFail=0,fragOK=0,fragRejected=0,invalidRow=0,ackTx=0,ackFail=0;
class Receiver:public NimBLEScanCallbacks{
 void onResult(const NimBLEAdvertisedDevice* d) override{
  uint64_t id;portENTER_CRITICAL(&mux);id=node.id;portEXIT_CRITICAL(&mux);
  ArrayMsg m;
  if(!d->haveManufacturerData())return;
  auto bytes=d->getManufacturerData();if(bytes.size()!=sizeof(m))return;
  memcpy(&m,bytes.data(),sizeof(m));
  const bool fragment=m.company==0xffff&&m.magic==0xd9&&m.version==1&&recordKind(m.kind);
  const bool valid=mac(m,true,id);
  if(fragment){portENTER_CRITICAL(&mux);++fragRaw;if(valid)++fragOK;else ++fragAuthFail;portEXIT_CRITICAL(&mux);}
  if(!valid)return;
  if(m.kind!=1&&m.kind!=3&&!recordKind(m.kind))return;
  portENTER_CRITICAL(&mux);
  if(m.kind==1&&m.count<=RECORD_CAP){
   if(!node.id)node.id=m.id;
   if(node.id==m.id){
    node.seen=millis();node.reported=m.slot;
    if(node.seq!=m.seq){node.seq=m.seq;node.count=m.count;node.received=0;node.mask=0;}
    else if(node.count!=m.count){node.count=m.count;node.received=0;node.mask=0;}
   }
  }else if(m.kind==3&&node.id==m.id&&m.count<=RECORD_CAP){
   node.seen=millis();node.count24=m.count;node.bandSeq=m.seq;node.bandSeen=true;
  }else if(recordKind(m.kind)&&id&&id==node.id&&m.slot==1&&node.seq&&m.seq==node.seq&&m.count==node.received&&node.received<node.count){
   node.seen=millis();uint8_t part=m.kind-4;
   memcpy(node.records[node.received]+part*8,&m.id,8);
   node.mask|=(1u<<part);
   if(node.mask==31){
    uint8_t ch=node.records[node.received][6];
    if(ch>=1&&ch<=177)++node.received;else ++invalidRow;
    node.mask=0;
   }
  }else if(fragment){++fragRejected;}
  portEXIT_CRITICAL(&mux);
 }
} receiver;
void setup(){
 Serial.begin(115200);adv=startRadio("GRID-MANAGER",&receiver);
 Serial.println(adv?"[MANAGER] RECORD DIAG / ONLINE":"[MANAGER] INIT FAILED");
}
void loop(){
 if(!adv){delay(1000);return;}
 static uint32_t last=0,printAt=0;
 static bool ackTurn=false;
 static uint16_t printedSeq=0;
 uint32_t now=millis();
 if(now-last>=700){
  last=now;uint64_t id;uint16_t survey,received;
  portENTER_CRITICAL(&mux);id=node.id;survey=node.seq;received=node.received;portEXIT_CRITICAL(&mux);
  if(id){
   ArrayMsg m;m.id=id;m.slot=1;
   if(ackTurn&&survey){m.kind=10;m.seq=survey;m.count=received;}
   else{m.kind=2;m.seq=++sequence;}
   const bool sent=sendMsg(adv,m);if(m.kind==10){if(sent)++ackTx;else ++ackFail;}if(!sent)Serial.println("[MANAGER] advertise failed");
   ackTurn=!ackTurn;
  }
 }
 if(now-printAt>=5000){
  printAt=now;static Node snapshot;
  uint32_t raw,bad,ok,rejected,invalid;
  portENTER_CRITICAL(&mux);snapshot=node;raw=fragRaw;bad=fragAuthFail;ok=fragOK;rejected=fragRejected;invalid=invalidRow;portEXIT_CRITICAL(&mux);
  Serial.printf("[M DIAG] raw=%lu auth_ok=%lu auth_fail=%lu rejected=%lu invalid=%lu mask=0x%02X ack_tx=%lu ack_fail=%lu\n",(unsigned long)raw,(unsigned long)ok,(unsigned long)bad,(unsigned long)rejected,(unsigned long)invalid,snapshot.mask,(unsigned long)ackTx,(unsigned long)ackFail);
  const Node& n=snapshot;
  if(!n.id){Serial.println("[MANAGER] slot=1 EMPTY");return;}
  Serial.printf("[MANAGER] slot=1 id=%012llX %s confirmed=%u survey=%u records=%u/%u\n",(unsigned long long)n.id,millis()-n.seen<15000?"ONLINE":"STALE",n.reported==1,n.seq,n.received,n.count);
  if(n.seq&&n.received==n.count&&n.bandSeen&&n.bandSeq==n.seq&&printedSeq!=n.seq){
   uint16_t unique=0,a=0,b=0,raw24=0;
   for(uint16_t i=0;i<n.count;++i){
    uint8_t ch=n.records[i][6];if(ch<=14)++raw24;
    bool duplicate=false;for(uint16_t j=0;j<i;++j)if(!memcmp(n.records[i],n.records[j],6)){duplicate=true;break;}
    if(!duplicate){++unique;if(ch<=14)++a;else ++b;}
   }
   Serial.printf("[MANAGER] COMPLETE survey=%u received=%u unique=%u duplicates=%u 2G=%u 5G=%u band_check=%s\n",n.seq,n.received,unique,n.count-unique,a,b,raw24==n.count24?"PASS":"FAIL");
   for(uint16_t i=0;i<n.count;++i)Serial.printf("[MANAGER] record=%u CH=%u RSSI=%d\n",i+1,n.records[i][6],(int)(int8_t)n.records[i][7]);
   printedSeq=n.seq;
  }
 }
 delay(20);
}
