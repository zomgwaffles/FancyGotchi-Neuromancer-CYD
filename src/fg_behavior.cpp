#include "fg_behavior.h"
#include "fg_apdb.h"
#include "fg_storage.h"
#include "fg_wardrive.h"
#include "fg_intrusion.h"
#include <cstring>
#include <cstdio>
#include <esp_system.h>

namespace {
constexpr uint32_t LINE_MS = 6000UL;
constexpr uint32_t GRIN_BLINK_MS = 3000UL;
constexpr uint32_t GRIN_HOLD_MS = 500UL;
constexpr uint32_t START_SMILE_MS = 750UL;
constexpr uint32_t LOOK_MS = 1800UL;   // original Neuromancer LINE_SECONDS
constexpr uint32_t GLOBAL_GAP_MS = 15000UL;
constexpr uint8_t QUEUE_MAX = 3;       // original Neuromancer QUEUE_MAX
constexpr uint32_t QUIET_AFTER_MS = 45000UL;
constexpr uint32_t SLEEP_AFTER_MS = 180000UL;
constexpr uint32_t QUIET_MESSAGE_GAP_MS = 90000UL;
constexpr uint32_t BUSY_MESSAGE_GAP_MS = 60000UL;
constexpr uint32_t RECOVERY_MESSAGE_GAP_MS = 60000UL;

struct Pending { const char* text; uint8_t priority; };
Pending queue[QUEUE_MAX];
uint8_t pendingCount=0;
char displayed[48] = {};
const char* portrait="awake";
uint32_t shownAt=0;
uint32_t lastFault[2]={}, lastStorageRecovery=0,lastOverload=0,lastIce=0;
uint32_t takeoverEndedAt=0;
bool takeoverSeen=false, postTakeover=false;
uint32_t lastFrameAt=0;
uint32_t lastDiscoveryAt=0;
uint32_t lastQuietMessageAt=0;
uint32_t lastBusyMessageAt=0;
uint32_t lastRecoveryMessageAt=0;
uint32_t lastBurstMessageAt=0;
uint32_t lastRunDialogueAt=0;
uint32_t lastPassiveDialogueAt=0;
uint32_t lastOperatorAt=0,lastRunNewAt=0,lastSadAt=0,lastLonelyAt=0,iceUntil=0;
uint32_t previousRunNew=0;
bool sleeping=false;
uint8_t dryState=0;
const char* lastChoice=nullptr;
uint32_t dropPulseUntil=0,storagePulseUntil=0;
uint32_t startupUntil=0;
uint32_t discoveryPulseUntil=0;
uint32_t lastFrames=0;
uint32_t lastUnique=0;
uint32_t lastDrops=0;
uint32_t lastEapol=0;
uint32_t lastSDProblems=0;
uint32_t lastSDNotice=0;
uint32_t lastEapolNotice=0;
uint32_t lastNew=0, lastOpen=0;
uint32_t rateBuckets[60]={};
uint32_t rateTotal=0, bucketAt=0;
uint32_t runBuckets[60]={}, runRate=0,runBucketAt=0;
uint8_t runBucketIndex=0;
uint8_t bucketIndex=0;
uint32_t lastArchitecture=0,lastHeavy=0,lastExtreme=0,lastOpenNotice=0,lastGeneric=0;
uint32_t genericPending=0;
constexpr uint32_t SCAN_GAP=120000UL;
bool due(uint32_t now,uint32_t last,uint32_t gap){return (uint32_t)(now-last)>=gap;}
void advanceRate(uint32_t now,uint32_t delta){
  uint32_t steps=(uint32_t)(now-bucketAt)/1000UL;
  if(steps>=60){memset(rateBuckets,0,sizeof(rateBuckets));rateTotal=0;bucketIndex=0;bucketAt+=steps*1000UL;}
  else while(steps--){bucketIndex=(bucketIndex+1)%60;rateTotal-=rateBuckets[bucketIndex];rateBuckets[bucketIndex]=0;bucketAt+=1000UL;}
  rateBuckets[bucketIndex]+=delta;rateTotal+=delta;
}
// Separate real-session discovery rate from the passive boot-wide dialogue
// rate. A busy desk before RUN must not immediately trigger a run mood.
void advanceRunRate(uint32_t now,uint32_t delta,bool reset){
  if(reset){memset(runBuckets,0,sizeof(runBuckets));runRate=0;runBucketIndex=0;runBucketAt=now;}
  uint32_t steps=(now-runBucketAt)/1000UL;
  if(steps>=60){memset(runBuckets,0,sizeof(runBuckets));runRate=0;runBucketIndex=0;runBucketAt+=steps*1000UL;}
  else while(steps--){runBucketIndex=(runBucketIndex+1)%60;runRate-=runBuckets[runBucketIndex];runBuckets[runBucketIndex]=0;runBucketAt+=1000UL;}
  runBuckets[runBucketIndex]+=delta;runRate+=delta;
}
template<size_t N> const char* choose(const char* const (&pool)[N]) {size_t n=esp_random()%N; if(N>1 && lastChoice && !strcmp(pool[n],lastChoice))n=(n+1+esp_random()%(N-1))%N; lastChoice=pool[n];return pool[n];}
bool initialized=false;
bool priorRunning=false;
bool priorGridRunning=false;
uint32_t grinUntil=0;
uint32_t grinBlinkStart=0;
uint32_t smileUntil=0;
uint32_t nextLookAt=0;
uint32_t lookUntil=0;
bool lookRight=false;

// Literal lines from the original project's locale/neuromancer/LC_MESSAGES/voice.po.
// These are only used for events that this passive ESP32 can actually observe.
constexpr const char* bootLines[]={"Jacking in ... online!","Deck's hot. Go."};

constexpr const char* scanningLines[]={"Scanning the grid","The matrix provides.","Console cowboy, riding.","This grid is mine now."};
constexpr const char* quietLines[]={"NULL SIGNAL.","The sky is dead channel.","Grid's empty tonight.","Flatlined. Pure boredom.","Cold out here.","Molly would've left by now.","Not even a ghost in here.","Dead air in Chiba."};
constexpr const char* overloadLines[]={"Bad day in Chiba.","That went badly.","Cheap Chiba hardware.","This deck is choking.","Too much noise in the matrix."};

constexpr const char* storageLines[]={"That went badly.","Cold out here.","Bad day in Chiba."};
constexpr const char* sadLines[]={"Chiba blues.","Nothing but dead circuits.","The matrix feels cold.","Even the Sprawl goes quiet."};
constexpr const char* lonelyLines[]={"Just me and the deck.","Anybody in the matrix?","Even Dixie would be company.","Alone in the Sprawl."};
constexpr const char* sleepLines[]={"Drifting into simstim.","Later, cowboy.","Dreaming in cyberspace.","Going flatline for a while."};
constexpr const char* wakeLines[]={"Back in the matrix.","Chiba never sleeps.","Jack me back in.","Simstim's over."};
constexpr const char* iceLines[]={"ICE shattered.","Wintermute would approve.","Another layer of ICE gone.","Clean break, cowboy."};
constexpr const char* happyLines[]={"The Sprawl is singing.","Pure cyberspace, cowboy.","Dixie, you seeing this?","The matrix is wide open."};
constexpr const char* grinLines[]={"New run on the grid.","Chiba, here we come.","Let's ride the matrix.","Time to jack in, cowboy."};
constexpr const char* brokenLines[]={"That went badly.","Flatlined in the Sprawl.","My deck's gone dark.","Get me out of simstim."};

bool enqueue(const char* s,uint8_t priority=1) {
  const uint32_t now=millis();
  if(priority<4 && (FGIntrusion::active() || takeoverSeen || (postTakeover && !due(now,takeoverEndedAt,GLOBAL_GAP_MS)) || (displayed[0] && !due(now,shownAt,GLOBAL_GAP_MS)) || pendingCount)) return false;
  if(!s || !*s) return false;
  for(uint8_t i=0;i<pendingCount;++i) if(strcmp(queue[i].text,s)==0)return false;
  if(strcmp(displayed,s)==0)return false;
  if(pendingCount==QUEUE_MAX){
    if(priority<queue[pendingCount-1].priority)return false;
    --pendingCount;
  }
  uint8_t pos=pendingCount;
  while(pos && queue[pos-1].priority<priority){queue[pos]=queue[pos-1];--pos;}
  queue[pos]={s,priority};++pendingCount;
  Serial.printf("[BEHAVIOR] queued=%s depth=%u\n",s,(unsigned)pendingCount);
  return true;
}
void stepDisplay(uint32_t now) {
  if(!pendingCount) return;
  if(displayed[0] && queue[0].priority<4 && !due(now,shownAt,GLOBAL_GAP_MS)) return;
  const char* s=queue[0].text;
  for(uint8_t i=1;i<pendingCount;i++) queue[i-1]=queue[i];
  --pendingCount;
  strncpy(displayed,s,sizeof(displayed)-1);
  displayed[sizeof(displayed)-1]='\0';
  shownAt=now;
  Serial.printf("[BEHAVIOR] display=%s remaining=%u\n",displayed,(unsigned)pendingCount);
}
}
namespace FGBehavior {
void begin(){
  pendingCount=0; displayed[0]='\0'; portrait="awake";
  uint32_t now=millis();
  lastFault[0]=lastFault[1]=lastStorageRecovery=lastOverload=lastIce=now-60000UL;
  takeoverSeen=postTakeover=false;
  lastOperatorAt=lastRunNewAt=now;
  lastPassiveDialogueAt=now; sleeping=false;dryState=0;iceUntil=0;
  lastFrameAt=now; lastDiscoveryAt=now; shownAt=now-LINE_MS;
  startupUntil=now+3000UL;
  bucketAt=now;bucketIndex=0;rateTotal=0;memset(rateBuckets,0,sizeof(rateBuckets));
  lastNew=0;lastOpen=0;genericPending=0;
  advanceRunRate(now,0,true);previousRunNew=0;
  lastArchitecture=now-120000UL;lastHeavy=now-60000UL;lastExtreme=now-60000UL;
  lastOpenNotice=now-60000UL;lastGeneric=now-30000UL;
  initialized=false; priorRunning=false;
  priorGridRunning=false; grinUntil=0; smileUntil=0; lookUntil=0;
  nextLookAt=now+12000UL;
  enqueue(bootLines[0]);
  Serial.println("[BEHAVIOR] dialogue scheduler active; global=15s passive=30s");
}
void operatorActivity(){lastOperatorAt=millis();}
void faultCompleted(bool storage){
  const uint32_t now=millis();
  if(storage) storagePulseUntil=now+5500UL;
  else dropPulseUntil=now+5500UL;
  const unsigned i=storage?1:0;
  if(due(now,lastFault[i],60000UL) && enqueue(storage?choose(storageLines):"Black ICE. I feel it.",4)) lastFault[i]=now;
}
void storageRecovered(){const auto now=millis();if(due(now,lastStorageRecovery,60000UL) && enqueue("Deck's back online.",3))lastStorageRecovery=now;}
void packetOverload(){const auto now=millis();dropPulseUntil=now+5500UL;if(due(now,lastOverload,60000UL) && enqueue(choose(overloadLines),3))lastOverload=now;}
void iceCompleted(){const auto now=millis();iceUntil=now+6000UL;if(due(now,lastIce,60000UL) && enqueue(choose(iceLines),3))lastIce=now;}
void update(const FGSnapshot& s, bool presentationAllowed){
  const uint32_t now=millis();
  const bool takeover=FGIntrusion::active();
  if(takeover){takeoverSeen=true;pendingCount=0;}
  else if(takeoverSeen){takeoverSeen=false;postTakeover=true;takeoverEndedAt=now;}
  if(postTakeover && due(now,takeoverEndedAt,GLOBAL_GAP_MS))postTakeover=false;
  if(!initialized){
    lastFrames=s.frames; lastUnique=s.discoveries; lastDrops=s.dropped;
    lastEapol=s.eapolObserved;
    lastSDProblems=FGAPDB::status().ioErrors + FGStorage::snapshot().errors;
    priorRunning=s.running; initialized=true;
    if(s.running) enqueue(bootLines[1]);
  }
  // Channel hops alone do not constitute discoveries, captures, or mood events.
  if(s.frames!=lastFrames) lastFrameAt=now;
  if(s.discoveries>lastUnique){
    lastDiscoveryAt=now;
    discoveryPulseUntil=now+4500UL;
    // Mood remains reactive; dialogue is gated below.
    Serial.printf("[BEHAVIOR] discovery=%u\n",(unsigned)(s.discoveries-lastUnique));
  }
  const auto db=FGAPDB::status();
  const uint32_t delta=db.newThisBoot-lastNew;
  const uint32_t openDelta=db.openNewThisBoot-lastOpen;
  lastNew=db.newThisBoot;lastOpen=db.openNewThisBoot;
  advanceRate(now,delta);
  genericPending+=delta;
  if(s.running && rateTotal>=800){
    if(delta && due(now,lastExtreme,60000UL)){
      if(enqueue("So much data out there!",3)){lastExtreme=now;lastHeavy=now;}
    }
  }else if(s.running && rateTotal>=400){
    if(delta && due(now,lastHeavy,60000UL)){
      if(enqueue("This deck sings.",2))lastHeavy=now;
    }
  }
  if(s.running && s.activeAPs>=50 && due(now,lastArchitecture,120000UL)){
    if(enqueue("Curious architecture.",2))lastArchitecture=now;
  }
  if(openDelta && due(now,lastOpenNotice,60000UL)){
    if(enqueue("Free the data.",2))lastOpenNotice=now;
  }
  if(rateTotal<400 && genericPending>=10 && due(now,lastGeneric,30000UL)){
    if(enqueue((esp_random()%2)? "My crime was curiosity." : choose(happyLines))){lastGeneric=now;genericPending=0;}
  }

  lastEapol=s.eapolObserved;
  uint32_t sdProblems=FGAPDB::status().ioErrors + FGStorage::snapshot().errors;

  lastSDProblems=sdProblems;
  if(!s.running && priorRunning && (uint32_t)(now-lastRecoveryMessageAt)>=RECOVERY_MESSAGE_GAP_MS){
    if(enqueue(choose(brokenLines),3))lastRecoveryMessageAt=now; // scanner actually stopped
  }
  if(s.running && !priorRunning) enqueue(scanningLines[0]);
  priorRunning=s.running;
  lastFrames=s.frames;
  lastUnique=s.discoveries;
  lastDrops=s.dropped;

  // Grid running is a real logging session, not passive scanner activity.
  const auto run=FGWardrive::status();
  const bool gridRunning=run.logging;
  const bool runActive=gridRunning&&!run.suspended;
  const uint32_t runDelta=runActive&&priorGridRunning&&run.newAPs>=previousRunNew?run.newAPs-previousRunNew:0;
  advanceRunRate(now,runDelta,!gridRunning||!priorGridRunning);
  if(runDelta){lastRunNewAt=now;dryState=0;}
  previousRunNew=run.newAPs;
  if(gridRunning && !priorGridRunning) {
    pendingCount=0; // discard stale idle dialogue at the session boundary
    enqueue(choose(grinLines),2);
    lastRunNewAt=now;dryState=0;lastSadAt=now-120000UL;lastLonelyAt=now-180000UL;
    lastRunDialogueAt=now;
    grinBlinkStart=now;
    grinUntil=now+GRIN_BLINK_MS+GRIN_HOLD_MS;
    smileUntil=grinUntil+START_SMILE_MS;
    lookUntil=0;
    nextLookAt=smileUntil+6500UL;
    Serial.println("[BEHAVIOR] GRID_START blink=3000ms grin_hold=500ms smile=750ms");
  } else if(!gridRunning && priorGridRunning) {
    pendingCount=0;
    enqueue("Good hunting, cowboy.",2);
    grinUntil=0;
    smileUntil=0;
    lookUntil=0;
    nextLookAt=now+12000UL;
    Serial.println("[BEHAVIOR] GRID_STOP passive");
  }
  priorGridRunning=gridRunning;
  const bool shouldSleep=!gridRunning && s.running && due(now,lastOperatorAt,SLEEP_AFTER_MS);
  if(shouldSleep && !sleeping){enqueue(choose(sleepLines),2);sleeping=true;}
  else if(!shouldSleep && sleeping){sleeping=false;enqueue(choose(wakeLines),2);}
  const uint32_t dry=now-lastRunNewAt;
  if(gridRunning && s.running){
    if(dry>=180000UL && (dryState!=2 || due(now,lastLonelyAt,180000UL))){dryState=2;lastLonelyAt=now;enqueue(choose(lonelyLines),2);}
    else if(dry>=90000UL && dry<180000UL && (dryState!=1 || due(now,lastSadAt,120000UL))){dryState=1;lastSadAt=now;enqueue(choose(sadLines),2);}
    else if(dry<90000UL)dryState=0;
  }else dryState=0;
  // A running session deserves occasional context even when discovery thresholds
  // are not reached. Never claim captures or discoveries that did not occur.
  if(gridRunning && s.running && !dryState && due(now,lastRunDialogueAt,30000UL) && !pendingCount){
    if(enqueue(strcmp(displayed,scanningLines[0])==0 ? scanningLines[2] : scanningLines[0]))lastRunDialogueAt=now;
  }
  // Defer a glance while a critical expression or popup has priority. Do
  // not silently consume the scheduled glance behind another screen.
  const bool criticalFace=!s.running||run.suspended||takeover||!presentationAllowed||
    (int32_t)(storagePulseUntil-now)>0||(int32_t)(dropPulseUntil-now)>0||
    (int32_t)(iceUntil-now)>0||(int32_t)(smileUntil-now)>0||sleeping;
  if(criticalFace){
    lookUntil=0;
  }else if((int32_t)(now-nextLookAt)>=0){
    lookRight=!lookRight;
    lookUntil=now+LOOK_MS;
    nextLookAt=now+(gridRunning?8500UL:15000UL);
  }
  const uint32_t idle=(uint32_t)(now-lastFrameAt);
  // Moods follow measured activity and session state; upload remains a preview
  // unless a real upload event supplies that state.
  if(!s.running) portrait="broken"; // actual passive scanner stopped
  else if((int32_t)(storagePulseUntil-now)>0) portrait="broken";
  else if((int32_t)(dropPulseUntil-now)>0) portrait="angry";
  else if((int32_t)(iceUntil-now)>0) portrait="ice";
  else if((int32_t)(grinUntil-now)>0) portrait="grin";
  else if((int32_t)(smileUntil-now)>0) portrait="happy";
  else if(sleeping) portrait="sleep";
  else if(!criticalFace&&(int32_t)(lookUntil-now)>0) portrait=lookRight?"look_r":"look_l";
  else if(gridRunning && !run.suspended && dryState==0 && runRate>=800 && dry<60000UL) portrait="excited";
  else if(gridRunning && !run.suspended && dryState==0 && runRate>=400 && dry<60000UL) portrait="grit";
  else if((int32_t)(discoveryPulseUntil-now)>0) portrait="happy";
  else if(dryState==2) portrait="lonely";
  else if(dryState==1) portrait="sad";
  else if(gridRunning && !run.suspended && s.activeAPs>=50 && idle<QUIET_AFTER_MS) portrait="curious";
  else if(idle>=QUIET_AFTER_MS) portrait="bored";
  else if((int32_t)(startupUntil-now)>0) portrait="look_r";
  else portrait="awake";

  if(s.running && !sleeping && !dryState && idle>=QUIET_AFTER_MS && (uint32_t)(now-lastQuietMessageAt)>=QUIET_MESSAGE_GAP_MS){
    if(enqueue(choose(quietLines)))lastQuietMessageAt=now;
  }
  // Faint periodic scanning dialogue is event-/activity-gated, not unconditional 8s rotation.
  if(gridRunning && !dryState && s.running && s.frames!=0 && idle<QUIET_AFTER_MS &&
     rateTotal<400 && (uint32_t)(now-lastDiscoveryAt)>=BUSY_MESSAGE_GAP_MS &&
     (uint32_t)(now-lastBurstMessageAt)>=SCAN_GAP){
    if(enqueue(scanningLines[1 + esp_random()%((sizeof(scanningLines)/sizeof(scanningLines[0]))-1)]))lastBurstMessageAt=now;
  }
  // Passive monitoring is independent of GPS and real logging.
  // A contextual fallback also replaces stale startup text on quiet desks.
  if(!gridRunning && s.running && due(now,lastPassiveDialogueAt,30000UL) &&
     due(now,shownAt,30000UL) && !pendingCount) {
    const char* line = sleeping ? choose(sleepLines) :
      (idle>=QUIET_AFTER_MS ? choose(quietLines) :
        (strcmp(displayed,bootLines[0])==0 ? bootLines[1] : choose(scanningLines)));
    if(enqueue(line))lastPassiveDialogueAt=now;
  }
  // Don't consume pending lines while a takeover obscures the footer.
  if(presentationAllowed && !takeover && (!postTakeover || (pendingCount && queue[0].priority>=4))) stepDisplay(now);
}
const char* face(){return portrait;}
bool grinBlinkInverse(){
  if(!priorGridRunning || !grinUntil) return false;
  const uint32_t elapsed=(uint32_t)(millis()-grinBlinkStart);
  return elapsed<GRIN_BLINK_MS && ((elapsed/500UL)%2UL==1UL);
}
const char* message(){return displayed[0] ? displayed : bootLines[0];}
}
