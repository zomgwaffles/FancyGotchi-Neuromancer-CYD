#include "array_protocol.h"
static NimBLEAdvertising* adv=nullptr;
struct Node {uint64_t id=0;uint32_t seen=0;uint16_t count=0,seq=0;uint8_t reported=0;uint16_t count24=0,bandSeq=0;bool bandSeen=false;};
static Node nodes[3];
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
static uint16_t sequence=0;
class Receiver:public NimBLEScanCallbacks{
 void onResult(const NimBLEAdvertisedDevice* d) override{
  ArrayMsg m;if(!decode(d,m)||(m.kind!=1&&m.kind!=3))return;
  portENTER_CRITICAL(&mux);
  int idx=-1;
  for(int i=0;i<3;++i)if(nodes[i].id==m.id){idx=i;break;}
  if(idx<0&&m.kind==1)for(int i=0;i<3;++i)if(!nodes[i].id){idx=i;nodes[i].id=m.id;break;}
  if(idx>=0){auto& n=nodes[idx];n.seen=millis();if(m.kind==1){n.count=m.count;n.seq=m.seq;n.reported=m.slot;}else{n.count24=m.count;n.bandSeq=m.seq;n.bandSeen=true;}}
  portEXIT_CRITICAL(&mux);
 }
} receiver;
void setup(){
 Serial.begin(115200);
 adv=startRadio("GRID-MANAGER",&receiver);
 Serial.println(adv?"[MANAGER] SINGLE NODE AUTO / BENCH ONLINE":"[MANAGER] INIT FAILED");
}
void loop(){
 if(!adv){delay(1000);return;}
 static uint32_t last=0,printAt=0;static uint8_t cursor=0;
 uint32_t now=millis();
 if(now-last>=700){
  last=now;Node n;
  portENTER_CRITICAL(&mux);n=nodes[cursor];portEXIT_CRITICAL(&mux);
  if(n.id){ArrayMsg m;m.kind=2;m.id=n.id;m.slot=cursor+1;m.seq=++sequence;
   if(!sendMsg(adv,m))Serial.println("[MANAGER] assignment advertise failed");}
  cursor=(cursor+1)%3;
 }
 if(now-printAt>=5000){
  printAt=now;
  for(int i=0;i<3;++i){Node n;portENTER_CRITICAL(&mux);n=nodes[i];portEXIT_CRITICAL(&mux);
   if(!n.id){Serial.printf("[MANAGER] slot=%d EMPTY\n",i+1);continue;}
   Serial.printf("[MANAGER] slot=%d id=%012llX %s confirmed=%u last_scan=%u seq=%u\n",i+1,(unsigned long long)n.id,millis()-n.seen<15000?"ONLINE":"STALE",n.reported==i+1,n.count,n.seq);
   if(n.seq&&n.bandSeen&&n.bandSeq==n.seq&&n.count24<=n.count)Serial.printf("[MANAGER] survey=%u 2G=%u 5G=%u total=%u\\n",n.seq,n.count24,n.count-n.count24,n.count);
   else Serial.println("[MANAGER] waiting for matching survey band report");
  }
 }
 delay(20);
}
