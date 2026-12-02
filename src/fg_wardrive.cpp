#include "fg_wardrive.h"
#include "fg_dualcore.h"
#include "fg_gps.h"
#include "fg_touch.h"
#include "fg_apdb.h"
#include "fg_runintel.h"
#include "fg_handshake.h"
#include "fg_storage.h"
#include "fg_web.h"
#include <Preferences.h>
#include <SD.h>
#include <SPI.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

// Real observations require GPS-supplied UTC + recent valid position. Never
// send simulated coordinates to the WiGLE CSV. No radio transmissions here.
namespace {
FGWardrive::Status st;
uint32_t started=0, lastSimWrite=0, lastRealWrite=0;
uint32_t pausedAt=0,lastRecoveryRmc=0;
uint8_t recoveryCount=0;
constexpr uint32_t GPS_FAULT_GRACE_MS=30000;
bool standaloneTools=false;
void warning(uint8_t code){st.warning=code;++st.warningSequence;}
void gate(bool allowed){
  if(st.gpsLoggingAllowed==allowed)return;
  st.gpsLoggingAllowed=allowed;
  FGStorage::setGpsLoggingAllowed(false);
  FGHandshake::discardIncomplete();
  FGCore::setGpsLoggingAllowed(allowed);
  FGAPDB::setGpsLoggingAllowed(allowed);
  if(allowed)FGStorage::setGpsLoggingAllowed(true);
}
uint32_t sessionNumber=0;
uint32_t lastErrorReport=0;
uint32_t lastBssidSaved[128]={};
uint8_t savedBssids[128][6]={};
size_t savedCount=0;
char realPath[32]="";
constexpr uint32_t LOG_INTERVAL_MS=5000;
constexpr uint32_t REPEAT_BSSID_MS=60000;
constexpr uint32_t CHECKPOINT_MS=60000;
uint32_t runAPBase=0,runCaptureBase=0,lastLifetimeCheckpoint=0;
uint64_t lifetimeBaseMs=0;
struct LifetimeRecord { uint64_t elapsedMs; uint32_t runs; uint32_t version; };
void saveLifetime(){
  Preferences p;
  const LifetimeRecord r={st.lifetimeElapsedMs,st.lifetimeRuns,1};
  if(!p.begin("fg-run-stats",false)){Serial.println("[WARDRIVE] lifetime NVS open failed");return;}
  if(p.putBytes("stats",&r,sizeof(r))!=sizeof(r))Serial.println("[WARDRIVE] lifetime NVS write failed");
  if(p.putULong64("cap",st.lifetimeCAP)!=sizeof(uint64_t))Serial.println("[WARDRIVE] CAP checkpoint failed");
  p.end();
}
void loadLifetime(){
  Preferences p; LifetimeRecord r{};
  if(p.begin("fg-run-stats",true)){
    if(p.getBytesLength("stats")==sizeof(r) && p.getBytes("stats",&r,sizeof(r))==sizeof(r) && r.version==1){st.lifetimeElapsedMs=r.elapsedMs;st.lifetimeRuns=r.runs;}
    st.lifetimeCAP=p.getULong64("cap",0);
    p.end();
  }
  lifetimeBaseMs=st.lifetimeElapsedMs;
}
void updateRun(uint32_t now,bool checkpoint){
  st.newAPs=FGAPDB::status().newThisBoot-runAPBase;
  if(st.suspended)return;
  st.elapsedMs=(uint32_t)(now-started);
  st.fourWayCaptures=FGHandshake::status().complete-runCaptureBase;
  st.lifetimeElapsedMs=lifetimeBaseMs+st.elapsedMs;
  if(checkpoint && (uint32_t)(now-lastLifetimeCheckpoint)>=CHECKPOINT_MS){saveLifetime();lastLifetimeCheckpoint=now;}
}

void error(const char*why) {
  ++st.errors;
  if(!lastErrorReport || (uint32_t)(millis()-lastErrorReport)>10000){
    Serial.printf("[WARDRIVE] SD error: %s total=%lu\n",why,(unsigned long)st.errors);
    lastErrorReport=millis();
  }
}
bool startSD(){
  FGTouch::beginStorageBus();
  if (SD.begin(5,FGTouch::storageSPI(),4000000)) return true;
  FGTouch::endStorageBus();error("mount");return false;
}
void stopSD(){SD.end();FGTouch::endStorageBus();}
// Reserve a fresh filename for every real drive. Never silently append a new
// session to a previous drive's WiGLE log, and never overwrite prior files.
// This is done only at session start (NOT in the Wi-Fi callback).
bool reserveRealPath() {
  if (!startSD()) return false;
  bool found = false;
  for (unsigned n = 1; n <= 9999; ++n) {
    char candidate[32];
    snprintf(candidate, sizeof(candidate), "/NEURO%04u.CSV", n);
    if (!SD.exists(candidate)) {
      // Create and close immediately to reserve the filename; append later.
      File f = SD.open(candidate, FILE_WRITE);
      if (f) { f.close(); snprintf(realPath,sizeof(realPath),"%s",candidate); found = true; }
      else error("session file create");
      break;
    }
  }
  stopSD();
  if (!found) error("session file unavailable");
  return found;
}

void cleanSSID(const char*in,char*out,size_t n){
  if(n==0)return;size_t k=0;
  for(size_t i=0;in && in[i] && k+1<n;i++){
    char c=in[i];
    // Avoid malformed CSV rows and formula injection when spreadsheet-imported.
    if(c==','||c=='\n'||c=='\r'||c=='"'||c=='\t')c='_';
    if((unsigned char)c<32 || (unsigned char)c>126)c='_';
    if(k==0 && (c=='='||c=='+'||c=='-'||c=='@'))out[k++]='_';
    if(k+1<n)out[k++]=c;
  }
  out[k]=0;
}
bool simRow(const FGSnapshot& radio,uint32_t elapsed){
  if(!startSD())return false;
  const bool exists=SD.exists("/NEURO_SIM.CSV");
  File f=SD.open("/NEURO_SIM.CSV",FILE_APPEND);
  if(!f){stopSD();error("sim open");return false;}
  if(!exists||f.size()==0){
    f.println("# SIMULATION ONLY - FAKE COORDINATES - NEVER UPLOAD");
    f.println("session,elapsed_ms,latitude_SIM,longitude_SIM,ap_count,frames,channel");
  }
  char row[136];snprintf(row,sizeof(row),"%lu,%lu,%.6f,%.6f,%u,%lu,%u",
    (unsigned long)sessionNumber,(unsigned long)elapsed,st.latitude,st.longitude,
    (unsigned)radio.activeAPs,(unsigned long)radio.frames,(unsigned)radio.channel);
  size_t n=f.println(row);f.flush();f.close();stopSD();
  if(!n)error("sim write");return n>0;
}
int lookup(const uint8_t*bssid){
  for(size_t i=0;i<savedCount;i++)if(memcmp(savedBssids[i],bssid,6)==0)return (int)i;
  return -1;
}
bool realRows(const FGNmea::Fix &gps){
  if (!realPath[0]) {error("no session filename");return false;}
  // Snapshot only recently seen APs, not every AP encountered since boot.
  static FGAccessPoint aps[128];
  const size_t count=FGCore::copyAccessPoints(aps,128,true,true);
  if(!count)return true;
  if(!startSD())return false;
  bool exists=SD.exists(realPath);
  File f=SD.open(realPath,FILE_APPEND);
  if(!f){stopSD();error("real open");return false;}
  if(!exists||f.size()==0){
    f.println("WigleWifi-1.6,appRelease=0.14,model=ESP32-CYD,release=Neuromancer,device=CYD,display=320x240,board=ESP32,brand=FancyGotchi");
    f.println("MAC,SSID,AuthMode,FirstSeen,Channel,Frequency,RSSI,CurrentLatitude,CurrentLongitude,AltitudeMeters,AccuracyMeters,RCOIs,MfgrId,Type");
  }
  bool allOk=true;const uint32_t now=millis();
  for(size_t i=0;i<count;i++){
    const FGAccessPoint &ap=aps[i];
    if(ap.ageSeconds>3 || ap.channel<1 || ap.channel>11)continue;
    int ix=lookup(ap.bssid);
    if(ix>=0 && (uint32_t)(now-lastBssidSaved[ix])<REPEAT_BSSID_MS)continue;
    char ssid[72];cleanSSID(ap.ssid,ssid,sizeof(ssid));
    char row[300];
    char altitude[32]="";
    if(gps.altitudeValid)snprintf(altitude,sizeof(altitude),"%.1f",(double)gps.altitudeM);
    // We lack reliable RSN/IE parsing. AuthMode left EMPTY, not misclassified.
    // AccuracyMeters also blank: NMEA satellites alone do not establish accuracy.
    snprintf(row,sizeof(row),
      "%02X:%02X:%02X:%02X:%02X:%02X,%s,,%s,%u,%u,%d,%.7f,%.7f,%s,,,,WIFI",
      ap.bssid[0],ap.bssid[1],ap.bssid[2],ap.bssid[3],ap.bssid[4],ap.bssid[5],
      ssid,gps.utc,(unsigned)ap.channel,(unsigned)(2407+ap.channel*5),
      (int)ap.rssi,gps.latitude,gps.longitude,altitude);
    if(!FGGps::hasFreshFix())break;
    if(!f.println(row)){allOk=false;error("real write");break;}
    ++st.observations;
    ++st.realObservations;
    ++st.lifetimeCAP;
    if(ix<0){
      if(savedCount<128)ix=(int)savedCount++;
      else ix=(int)(st.observations%128); // ring replaces oldest registry slot
    }
    memcpy(savedBssids[ix],ap.bssid,6);lastBssidSaved[ix]=now;
  }
  f.flush();f.close();stopSD();return allOk;
}
}
namespace FGWardrive {
void begin(){
  st=Status{};
  loadLifetime();
  Serial.println("[WARDRIVE] V0.14 GPS UART on GPIO35; WiGLE real logging requires valid GPS fix");
  Serial.println("[WARDRIVE] Simulation stays in /NEURO_SIM.CSV; real WiGLE requires valid GPS UTC+fix");
}
Status status(){return st;}
void notifyWebBlocked(){warning(4);}
void toggleSimulation(){
  if(st.logging) {Serial.println("[WARDRIVE] Stop real logging first");return;}
  st.simulated=!st.simulated;
  st.validFix=false;
  if(st.simulated){
    ++sessionNumber;started=millis();lastSimWrite=0;st.observations=0;
    Serial.println("[WARDRIVE] SIM ON, fake coordinates: NEVER upload");
  }else Serial.println("[WARDRIVE] SIM OFF");
}
bool finishRun(bool save){
  if(!st.decisionPending || st.logging || !realPath[0])return false;
  if(!save){
    if(!startSD())return false;
    const bool ok=!SD.exists(realPath) || (SD.remove(realPath)&&!SD.exists(realPath));
    stopSD();if(!ok){error("discard CSV");return false;}
  }
  Serial.printf("[WARDRIVE] CSV %s %s\n",save?"SAVED":"DISCARDED",realPath);
  st.decisionPending=false;realPath[0]=0;return true;
}
void toggleRealSession(){
  if(st.decisionPending)return;
  if(st.logging){
    FGRunIntel::stop();
    updateRun(millis(),false);
    st.logging=false;st.suspended=false;st.gpsFault=false;
    st.decisionPending=true;
    ++st.lifetimeRuns;
    saveLifetime();
    Serial.printf("[WARDRIVE] REAL SESSION STOPPED file=%s observations=%lu errors=%lu\n",
      realPath,(unsigned long)st.observations,(unsigned long)st.errors);
    return;
  }
  if(st.simulated){Serial.println("[WARDRIVE] Stop SIM before real logging");return;}
  if(FGWeb::active()){Serial.println("[WARDRIVE] Disable COMMAND LINK before GRID RUN");return;}
  if(!FGGps::hasFreshFix() || !st.gpsLoggingAllowed){warning(1);Serial.println("[SAT LINK] ERR_GPS_001 RUN DENIED");return;}
  if(!reserveRealPath()) {
    Serial.println("[WARDRIVE] REAL SESSION BLOCKED: SD unavailable or filename allocation failed");
    return;
  }
  if(!FGRunIntel::start()){error("run registry init");st.decisionPending=true;finishRun(false);return;}
  if(!FGGps::hasFreshFix()){FGRunIntel::stop();st.decisionPending=true;finishRun(false);warning(1);return;}
  st.logging=true;st.suspended=false;st.gpsFault=false;started=millis();st.elapsedMs=0;lastRealWrite=0;st.observations=0;st.realObservations=0;st.newAPs=0;savedCount=0;
  runAPBase=FGAPDB::status().newThisBoot;
  runCaptureBase=FGHandshake::status().complete;st.fourWayCaptures=0;
  lifetimeBaseMs=st.lifetimeElapsedMs;lastLifetimeCheckpoint=started;
  Serial.printf("[WARDRIVE] REAL SESSION STARTED path=%s gps=%s\n",realPath,FGGps::hasFreshFix()?"FIX":"WAITING");
}
void setStandaloneTools(bool enabled){standaloneTools=enabled;if(enabled)gate(false);}
void checkGps(){
  const auto gps=FGGps::snapshot();
  const bool fresh=FGGps::hasFreshFix();
  const uint32_t now=millis();
  if(!fresh){
    recoveryCount=0;lastRecoveryRmc=0;
    if(st.logging && !st.suspended){
      updateRun(now,false);pausedAt=now;st.suspended=true;
      Serial.println("[SAT LINK] location logging held; waiting for fresh fix");
    }
    if(st.logging && st.suspended && !st.gpsFault &&
       uint32_t(now-pausedAt)>=GPS_FAULT_GRACE_MS &&
       (!gps.lastRmcMs || uint32_t(now-gps.lastRmcMs)>=GPS_FAULT_GRACE_MS)){
      st.gpsFault=true;warning(2);
      Serial.println("[SAT LINK] ERR_GPS_002 sustained fix loss; logging remains held");
    }
    gate(false);return;
  }
  if(st.logging && st.suspended){
    if(gps.lastRmcMs!=lastRecoveryRmc){
      lastRecoveryRmc=gps.lastRmcMs;
      if(recoveryCount<3)++recoveryCount;
    }
    if(recoveryCount<3)return;
    started+=now-pausedAt;st.suspended=false;
    gate(true);lastRealWrite=now;
    const bool hadFault=st.gpsFault;st.gpsFault=false;
    if(hadFault)warning(3); // clear any active fault presentation; no recovery modal
    Serial.println("[SAT LINK] LOCATION LOGGING RESUMED");
  }else gate(!FGWeb::active() && !standaloneTools);
}
void tick(const FGSnapshot& radio){
  const FGNmea::Fix gps=FGGps::snapshot();
  const bool fresh=FGGps::hasFreshFix();
  st.validFix=!st.simulated && fresh;
  st.satellites=gps.satellites;
  st.speedKph=gps.speedKph;
  if(st.simulated){
    uint32_t now=millis();uint32_t elapsed=(uint32_t)(now-started);
    st.latitude=39.25+0.001*sin((double)elapsed/18000.0);
    st.longitude=-76.50+0.001*cos((double)elapsed/18000.0);
    if(lastSimWrite && (uint32_t)(now-lastSimWrite)<LOG_INTERVAL_MS)return;
    if(FGDualCore::transferBusy())return;
    lastSimWrite=now;
    if(fresh && st.gpsLoggingAllowed && simRow(radio,elapsed))++st.observations;
    return;
  }
  if(fresh){st.latitude=gps.latitude;st.longitude=gps.longitude;}
  else {st.latitude=0;st.longitude=0;}
  if(!st.logging)return;
  updateRun(millis(),true);
  if(st.suspended || !st.gpsLoggingAllowed)return;
  if(!fresh)return; // Logging pauses on loss of fix: NEVER write stale GPS.
  uint32_t now=millis();
  if(lastRealWrite && (uint32_t)(now-lastRealWrite)<LOG_INTERVAL_MS)return;
  if(FGDualCore::transferBusy())return;
  lastRealWrite=now;
  realRows(gps);
}
}
