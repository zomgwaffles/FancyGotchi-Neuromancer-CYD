#include "fg_storage.h"
#include "fg_touch.h"
#include "fg_handshake.h"
#include <SD.h>
#include <SPI.h>
#include <cstdio>

namespace {
FGStorageStats stats{};
uint32_t lastWrite = 0;
uint32_t lastErrorLog = 0;
constexpr uint32_t WRITE_GAP_MS = 2500;
constexpr uint32_t RETRY_GAP_MS = 5000;
constexpr size_t BATCH_LIMIT = 6;
// Explicitly bounded retry buffer: in-flight frames survive transient SD failures
// but not power loss. New frames remain in the core queue until space is available.
static FGPacketSample pending[BATCH_LIMIT];
static size_t pendingCount = 0;
bool gpsAllowed=false;

struct PcapGlobal {
  uint32_t magic = 0xa1b2c3d4;
  uint16_t major = 2;
  uint16_t minor = 4;
  int32_t thiszone = 0;
  uint32_t sigfigs = 0;
  uint32_t snaplen = FG_CAPTURE_SNAPLEN;
  uint32_t network = 105;
};
struct PcapRecord {
  uint32_t sec, usec, incl, orig;
};
static_assert(sizeof(PcapGlobal)==24, "PCAP global header size");
static_assert(sizeof(PcapRecord)==16, "PCAP record header size");

// This writer does not pretend an interrupted append was atomic. A card being
// removed mid-write may leave a partial trailing PCAP record. A separate offline
// repair/validation tool would be needed to guarantee recovery from that case.
// 0=retry-safe (no append began), 1=success, 2=append uncertain: do not replay
uint8_t writeBatch(const FGPacketSample* frames, size_t count) {
  FGTouch::beginStorageBus();
  if (!SD.begin(5,FGTouch::storageSPI(),4000000)) {
    FGTouch::endStorageBus();
    stats.present=false;
    return 0;
  }
  stats.present=true;
  const char* path="/NEURO.PCAP";
  bool fresh=!SD.exists(path);
  if(!fresh) {
    File check=SD.open(path,FILE_READ);
    if(!check){SD.end();FGTouch::endStorageBus();return 0;}
    const size_t length=check.size();
    if(length==0) fresh=true;
    else if(length<sizeof(PcapGlobal)) {check.close();SD.end();FGTouch::endStorageBus();return 0;}
    else {
      PcapGlobal header{};
      const bool valid=check.read(reinterpret_cast<uint8_t*>(&header),sizeof(header))==sizeof(header)
        && header.magic==0xa1b2c3d4 && header.major==2 && header.minor==4
        && header.snaplen==FG_CAPTURE_SNAPLEN && header.network==105;
      if(!valid){check.close();SD.end();FGTouch::endStorageBus();return 0;}
    }
    check.close();
  }
  File file=SD.open(path,fresh ? FILE_WRITE : FILE_APPEND);
  if(!file){SD.end();FGTouch::endStorageBus();return 0;}
  bool ok=true;
  if(fresh){PcapGlobal header{};ok=file.write(reinterpret_cast<const uint8_t*>(&header),sizeof(header))==sizeof(header);}
  for(size_t i=0;i<count && ok;++i){
    const auto &f=frames[i];
    if(f.savedLength>FG_CAPTURE_SNAPLEN){ok=false;break;}
    PcapRecord header{f.uptimeMs/1000UL,(f.uptimeMs%1000UL)*1000UL,f.savedLength,f.originalLength};
    ok=file.write(reinterpret_cast<const uint8_t*>(&header),sizeof(header))==sizeof(header)
      && file.write(f.frame,f.savedLength)==f.savedLength;
  }
  if(ok)file.flush();
  file.close();
  SD.end();FGTouch::endStorageBus();
  return ok?1:2;
}
}
namespace FGStorage {
void begin(bool enabled){
  stats={};stats.enabled=enabled;
  pendingCount=0;lastWrite=millis()-WRITE_GAP_MS;
  FGCore::enableSamples(enabled && gpsAllowed);
  Serial.printf("[STORAGE] logging=%s (SD CS=5 /NEURO.PCAP)\n",enabled?"ON":"OFF");
}
void setEnabled(bool enabled){
  if(stats.blocked && enabled){
    Serial.println("[STORAGE] Logging blocked by uncertain PCAP append; inspect file/reboot");
    return;
  }
  if(enabled==stats.enabled)return;
  stats.enabled=enabled;
  FGCore::enableSamples(enabled && gpsAllowed);
  if(!enabled){
    stats.droppedWhileOff+=(uint32_t)pendingCount;
    pendingCount=0;
    FGPacketSample discard{};
    while(FGCore::popSample(discard))++stats.droppedWhileOff;
  }
  Serial.printf("[STORAGE] logging=%s\n",enabled?"ON":"OFF");
}
void setGpsLoggingAllowed(bool allowed){
  if(gpsAllowed==allowed)return;
  gpsAllowed=allowed;
  FGCore::enableSamples(allowed && stats.enabled && !stats.blocked);
  if(!allowed){
    stats.droppedWhileOff+=(uint32_t)pendingCount;pendingCount=0;
    FGPacketSample discard{};
    while(FGCore::popSample(discard))++stats.droppedWhileOff;
  }
}
bool enabled(){return stats.enabled;}
FGStorageStats snapshot(){return stats;}
void tick(){
  if(!gpsAllowed || !stats.enabled || stats.blocked)return;
  const uint32_t now=millis();
  if((uint32_t)(now-lastWrite)<(pendingCount?RETRY_GAP_MS:WRITE_GAP_MS))return;
  lastWrite=now;
  if(!pendingCount){
    // Bounded work; do not write samples outside the explicitly authorized AP.
    for(unsigned i=0;i<12 && pendingCount<BATCH_LIMIT && FGCore::popSample(pending[pendingCount]);++i){
      const auto& f=pending[pendingCount];
      if(f.savedLength<=FG_CAPTURE_SNAPLEN && FGHandshake::captureAllowed(f.frame,f.savedLength,f.originalLength))++pendingCount;
      else ++stats.filteredByScope;
    }
  }
  if(!pendingCount)return;
  ++stats.attempts;
  const uint8_t result=writeBatch(pending,pendingCount);
  if(result!=1){
    ++stats.errors;stats.fault=true;
    if(result==2){
      // Partial append may have reached the card. Replay could duplicate or
      // worsen PCAP corruption: stop logging until user inspects the file.
      stats.blocked=true;
      stats.enabled=false;
      FGCore::enableSamples(false);
      Serial.println("[STORAGE] PCAP APPEND UNCERTAIN: logging halted; inspect /NEURO.PCAP");
      return;
    }
    ++stats.retries;
    if((uint32_t)(now-lastErrorLog)>=10000UL){
      Serial.printf("[STORAGE] PCAP retry retained=%u errors=%lu core_drop=%lu\n",
        (unsigned)pendingCount,(unsigned long)stats.errors,
        (unsigned long)FGCore::snapshot().dropped);
      lastErrorLog=now;
    }
    return;
  }
  stats.fault=false;
  // Count and classify only after the entire batch was handed to SD successfully.
  // Completeness is structural only; not cryptographic MIC verification.
  for(size_t i=0;i<pendingCount;++i){
    ++stats.saved;
    if(pending[i].savedLength<pending[i].originalLength)++stats.truncated;
    FGHandshake::acceptSaved(pending[i].frame,pending[i].savedLength,pending[i].originalLength,pending[i].uptimeMs);
  }
  Serial.printf("[STORAGE] PCAP +%u committed=%lu retries=%lu\n",
    (unsigned)pendingCount,(unsigned long)stats.saved,(unsigned long)stats.retries);
  pendingCount=0;

}
}
