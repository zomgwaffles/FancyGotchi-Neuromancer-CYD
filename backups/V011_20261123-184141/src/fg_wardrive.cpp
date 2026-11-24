#include "fg_wardrive.h"
#include "fg_touch.h"
#include <SD.h>
#include <SPI.h>
#include <math.h>
#include <stdio.h>

// Software-only desk-test foundation. There is deliberately NO GPS UART
// initialization in V0.10 and NO real WiGLE file created from fake coordinates.
// Live GPS/NMEA parsing and real wardrive exports come after desk verification.
namespace {
FGWardrive::Status st;
uint32_t started=0;
uint32_t lastWrite=0;
uint32_t lastLog=0;
uint32_t baselineFrames=0;
uint32_t session=0;
char path[32]="/NEURO_SIM.CSV";

bool logSample(const FGSnapshot& radio, uint32_t elapsed) {
  // Reuse the CYD SD bus protocol from existing PCAP code. Never from ISR.
  FGTouch::beginStorageBus();
  auto& bus=FGTouch::storageSPI();
  if(!SD.begin(5,bus,4000000)) {
    FGTouch::endStorageBus();
    return false;
  }
  const bool exists=SD.exists(path);
  File f=SD.open(path,FILE_APPEND);
  if(!f){SD.end();FGTouch::endStorageBus();return false;}
  if(!exists || f.size()==0) {
    f.println("# SIMULATION ONLY - NOT REAL GPS - DO NOT UPLOAD TO WIGLE/WDGWARS");
    f.println("session,elapsed_ms,latitude_SIM,longitude_SIM,ap_count,frames,channel");
  }
  char row[132];
  snprintf(row,sizeof(row),"%lu,%lu,%.6f,%.6f,%u,%lu,%u",
     (unsigned long)session,(unsigned long)elapsed,
     st.latitude,st.longitude,(unsigned)radio.activeAPs,
     (unsigned long)radio.frames,(unsigned)radio.channel);
  const size_t bytes=f.println(row);
  f.flush();f.close();SD.end();FGTouch::endStorageBus();
  return bytes>0;
}
}
namespace FGWardrive {
void begin(){
 st=Status{};
 Serial.println("[WARDRIVE] No GPS connected: real exports disabled. Use WARDRIVE HOLD for desk simulation.");
}
Status status(){return st;}
void toggleSimulation(){
 st.simulated=!st.simulated;
 st.validFix=false;
 st.latitude=0;st.longitude=0;
 if(st.simulated){
   ++session;started=millis();lastWrite=0;lastLog=0;baselineFrames=0;
   Serial.printf("[WARDRIVE] SIMULATION ON session=%lu; data is NOT WiGLE-compatible\n",(unsigned long)session);
 }else{
   Serial.printf("[WARDRIVE] SIMULATION OFF; saved_rows=%lu errors=%lu\n",
          (unsigned long)st.observations,(unsigned long)st.errors);
 }
}
void tick(const FGSnapshot& radio){
 if(!st.simulated)return;
 uint32_t now=millis();
 uint32_t elapsed=(uint32_t)(now-started);
 // Clearly synthetic test drive; coordinates in an arbitrary test area.
 // Small oscillation keeps coordinates bounded and visibly changing.
 st.latitude=39.250000+0.001*sin((double)elapsed/18000.0);
 st.longitude=-76.500000+0.001*cos((double)elapsed/18000.0);
 if(lastWrite && (uint32_t)(now-lastWrite)<5000) return;
 lastWrite=now;
 if(logSample(radio,elapsed)){++st.observations;
   if(!lastLog || now-lastLog>=15000){
     Serial.printf("[WARDRIVE] SIM CSV row=%lu lat=%.6f lon=%.6f (NOT REAL)\n",
        (unsigned long)st.observations,st.latitude,st.longitude);
     lastLog=now;
   }
 }else{++st.errors; if(!lastLog || now-lastLog>=15000){
   Serial.printf("[WARDRIVE] SIM SD ERROR count=%lu\n",(unsigned long)st.errors);lastLog=now;
 }}
}
}
