#include "fg_behavior.h"
#include "fg_apdb.h"
#include "fg_storage.h"
#include "fg_wardrive.h"
#include <cstring>
#include <cstdio>

namespace {
constexpr uint32_t LINE_MS = 6000UL;
constexpr uint32_t GRIN_BLINK_MS = 2000UL;
constexpr uint32_t GRIN_HOLD_MS = 500UL;
constexpr uint32_t START_SMILE_MS = 750UL;
constexpr uint32_t LOOK_MS = 1100UL;   // original Neuromancer LINE_SECONDS
constexpr uint8_t QUEUE_MAX = 3;       // original Neuromancer QUEUE_MAX
constexpr uint32_t QUIET_AFTER_MS = 45000UL;
constexpr uint32_t SLEEP_AFTER_MS = 180000UL;
constexpr uint32_t QUIET_MESSAGE_GAP_MS = 90000UL;
constexpr uint32_t BUSY_MESSAGE_GAP_MS = 60000UL;
constexpr uint32_t RECOVERY_MESSAGE_GAP_MS = 60000UL;

struct Pending { const char* text; };
Pending queue[QUEUE_MAX];
uint8_t pendingCount=0;
char displayed[48] = {};
const char* portrait="awake";
uint32_t shownAt=0;
uint32_t lastFrameAt=0;
uint32_t lastDiscoveryAt=0;
uint32_t lastQuietMessageAt=0;
uint32_t lastBusyMessageAt=0;
uint32_t lastRecoveryMessageAt=0;
uint32_t lastBurstMessageAt=0;
uint32_t dropPulseUntil=0;
uint32_t startupUntil=0;
uint32_t discoveryPulseUntil=0;
uint32_t lastFrames=0;
uint32_t lastUnique=0;
uint32_t lastDrops=0;
uint32_t lastEapol=0;
uint32_t lastSDProblems=0;
uint32_t lastSDNotice=0;
uint32_t lastEapolNotice=0;
uint32_t eventCounter=0;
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
constexpr const char* bootLines[]={"Case online. Jacking in...","Deck's hot. Go."};
constexpr const char* discoverLines[]={"Curious architecture.","So much data out there!","This deck sings.","My crime was curiosity.","Free the data."};
constexpr const char* scanningLines[]={"Scanning the grid","The matrix provides.","Good hunting, cowboy.","Console cowboy, riding.","This grid is mine now."};
constexpr const char* quietLines[]={"NULL SIGNAL.","The sky is dead channel.","Grid's empty tonight.","Flatlined. Pure boredom.","Cold out here."};
constexpr const char* overloadLines[]={"Bad day in Chiba.","Black ICE. I feel it.","That went badly."};
constexpr const char* inspectionLines[]={"Curious architecture.","This deck sings.","My crime was curiosity."};
constexpr const char* storageLines[]={"That went badly.","Cold out here.","Bad day in Chiba."};

void enqueue(const char* s) {
  if(!s || !*s) return;
  if(pendingCount && strcmp(queue[pendingCount-1].text,s)==0) return;
  if(!pendingCount && strcmp(displayed,s)==0) return;
  if(pendingCount==QUEUE_MAX) {
    // Same policy as Python: discard oldest pending line on overflow.
    for(uint8_t i=1;i<QUEUE_MAX;i++) queue[i-1]=queue[i];
    --pendingCount;
  }
  queue[pendingCount++].text=s;
  Serial.printf("[BEHAVIOR] queued=%s depth=%u\n",s,(unsigned)pendingCount);
}
void stepDisplay(uint32_t now) {
  if(!pendingCount) return;
  if(displayed[0] && (uint32_t)(now-shownAt)<LINE_MS) return;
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
  lastFrameAt=now; lastDiscoveryAt=now; shownAt=now-LINE_MS;
  startupUntil=now+3000UL;
  initialized=false; priorRunning=false;
  priorGridRunning=false; grinUntil=0; smileUntil=0; lookUntil=0;
  nextLookAt=now+12000UL;
  enqueue(bootLines[0]);
  Serial.println("[BEHAVIOR] original Neuromancer event queue active; hold=6s max=3");
}
void update(const FGSnapshot& s, bool presentationAllowed){
  const uint32_t now=millis();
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
    enqueue(discoverLines[eventCounter++ % (sizeof(discoverLines)/sizeof(discoverLines[0]))]);
    Serial.printf("[BEHAVIOR] discovery=%u\n",(unsigned)(s.discoveries-lastUnique));
  }
  if(s.dropped>lastDrops && (uint32_t)(now-lastBusyMessageAt)>=BUSY_MESSAGE_GAP_MS){
    enqueue(overloadLines[eventCounter++ % (sizeof(overloadLines)/sizeof(overloadLines[0]))]);
    lastBusyMessageAt=now;
    dropPulseUntil=now+5500UL;
  }
  if(s.eapolObserved>lastEapol &&
     (uint32_t)(now-lastEapolNotice)>60000UL) {
    // Observation only; never claim successful handshake capture here.
    enqueue(inspectionLines[eventCounter++ % (sizeof(inspectionLines)/sizeof(inspectionLines[0]))]);
    lastEapolNotice=now;
  }
  lastEapol=s.eapolObserved;
  uint32_t sdProblems=FGAPDB::status().ioErrors + FGStorage::snapshot().errors;
  if(sdProblems>lastSDProblems && (uint32_t)(now-lastSDNotice)>60000UL){
    enqueue(storageLines[eventCounter++ % (sizeof(storageLines)/sizeof(storageLines[0]))]);
    lastSDNotice=now;
  }
  lastSDProblems=sdProblems;
  if(!s.running && priorRunning && (uint32_t)(now-lastRecoveryMessageAt)>=RECOVERY_MESSAGE_GAP_MS){
    enqueue("That went badly."); // original locale; no reboot falsely claimed
    lastRecoveryMessageAt=now;
  }
  if(s.running && !priorRunning) enqueue(scanningLines[0]);
  priorRunning=s.running;
  lastFrames=s.frames;
  lastUnique=s.discoveries;
  lastDrops=s.dropped;

  // Grid running is a real logging session, not passive scanner activity.
  const bool gridRunning=FGWardrive::status().logging;
  if(gridRunning && !priorGridRunning) {
    enqueue("New run on the grid.");
    grinBlinkStart=now;
    grinUntil=now+GRIN_BLINK_MS+GRIN_HOLD_MS;
    smileUntil=grinUntil+START_SMILE_MS;
    lookUntil=0;
    nextLookAt=smileUntil+6500UL;
    Serial.println("[BEHAVIOR] GRID_START blink=2000ms grin_hold=500ms smile=750ms");
  } else if(!gridRunning && priorGridRunning) {
    grinUntil=0;
    smileUntil=0;
    lookUntil=0;
    nextLookAt=now+12000UL;
    Serial.println("[BEHAVIOR] GRID_STOP passive");
  }
  priorGridRunning=gridRunning;
  if((int32_t)(now-nextLookAt)>=0) {
    lookRight=!lookRight;
    lookUntil=now+LOOK_MS;
    nextLookAt=now+(gridRunning?8500UL:15000UL);
  }
  const uint32_t idle=(uint32_t)(now-lastFrameAt);
  // CYD deterministic mapping. States without an authentic passive source
  // (SAD/LONELY/ANGRY/UPLOAD) are present as artwork but never falsely claimed.
  if(!s.running) portrait="broken"; // actual passive scanner stopped
  else if((int32_t)(grinUntil-now)>0) portrait="grin";
  else if((int32_t)(smileUntil-now)>0) portrait="happy";
  else if((int32_t)(dropPulseUntil-now)>0) portrait="angry";
  else if((int32_t)(discoveryPulseUntil-now)>0) portrait="happy";
  else if((int32_t)(lookUntil-now)>0) portrait=lookRight?"look_r":"look_l";
  else if(!gridRunning && idle>=SLEEP_AFTER_MS) portrait="sleep";
  else if(idle>=QUIET_AFTER_MS) portrait="bored";
  else if((int32_t)(startupUntil-now)>0) portrait="look_r";
  else portrait="awake";

  if(s.running && idle>=QUIET_AFTER_MS && (uint32_t)(now-lastQuietMessageAt)>=QUIET_MESSAGE_GAP_MS){
    enqueue(quietLines[eventCounter++ % (sizeof(quietLines)/sizeof(quietLines[0]))]);
    lastQuietMessageAt=now;
  }
  // Faint periodic scanning dialogue is event-/activity-gated, not unconditional 8s rotation.
  if(s.running && s.frames!=0 && idle<QUIET_AFTER_MS &&
     (uint32_t)(now-lastDiscoveryAt)>=BUSY_MESSAGE_GAP_MS &&
     (uint32_t)(now-lastBurstMessageAt)>=BUSY_MESSAGE_GAP_MS){
    enqueue(scanningLines[1 + (eventCounter++ % ((sizeof(scanningLines)/sizeof(scanningLines[0]))-1))]);
    lastBurstMessageAt=now;
  }
  // Don't consume pending lines while a takeover obscures the footer.
  if(presentationAllowed) stepDisplay(now);
}
const char* face(){return portrait;}
bool grinBlinkInverse(){
  if(!priorGridRunning || !grinUntil) return false;
  const uint32_t elapsed=(uint32_t)(millis()-grinBlinkStart);
  return elapsed<GRIN_BLINK_MS && ((elapsed/500UL)%2UL==1UL);
}
const char* message(){return displayed[0] ? displayed : bootLines[0];}
}
