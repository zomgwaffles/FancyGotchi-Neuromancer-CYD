#include "fg_storage.h"
#include "fg_touch.h"
#include <SD.h>
#include <SPI.h>
#include <cstdio>

namespace {
FGStorageStats stats;
uint32_t lastAttempt = 0;
uint32_t lastWrite = 0;
uint32_t sequence = 0;
// PCAP: DLT_IEEE802_11=105; no FCS, timestamps are boot-relative.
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
  uint32_t sec;
  uint32_t usec;
  uint32_t incl;
  uint32_t orig;
};
static_assert(sizeof(PcapGlobal)==24, "PCAP global header size");
static_assert(sizeof(PcapRecord)==16, "PCAP packet header size");

bool writePending(const FGPacketSample* frames, size_t count) {
  FGTouch::beginStorageBus();
  auto& bus = FGTouch::storageSPI();
  // 4MHz conservative initialization, known SD CS=5 on target CYD.
  if (!SD.begin(5, bus, 4000000)) {
    FGTouch::endStorageBus();
    stats.present = false;
    ++stats.errors;
    return false;
  }
  stats.present = true;
  const char* path = "/NEURO.PCAP";
  bool fresh = !SD.exists(path);
  if (!fresh) {
    File check = SD.open(path, FILE_READ);
    const size_t n = check ? check.size() : 0;
    if (check) check.close();
    if (n == 0) fresh = true;
    else if (n < sizeof(PcapGlobal)) {
      // Never append to a damaged header; user must repair/remove file.
      ++stats.errors; SD.end(); FGTouch::endStorageBus(); return false;
    }
  }
  File file = SD.open(path, fresh ? FILE_WRITE : FILE_APPEND);
  if (!file) {
    ++stats.errors; SD.end(); FGTouch::endStorageBus(); return false;
  }
  bool ok = true;
  if (fresh) {
    PcapGlobal header;
    ok = file.write(reinterpret_cast<const uint8_t*>(&header),sizeof(header)) == sizeof(header);
  }
  for (size_t i=0; i<count && ok; ++i) {
    const FGPacketSample& f = frames[i];
    PcapRecord header{f.uptimeMs/1000UL, (f.uptimeMs%1000UL)*1000UL,
                      f.savedLength,f.originalLength};
    ok = file.write(reinterpret_cast<const uint8_t*>(&header),sizeof(header)) == sizeof(header) &&
         file.write(f.frame,f.savedLength) == f.savedLength;
    if (ok) { ++stats.saved; if (f.savedLength < f.originalLength) ++stats.truncated; }
  }
  file.flush(); file.close();
  SD.end();
  FGTouch::endStorageBus();
  if (!ok) ++stats.errors;
  return ok;
}
}
namespace FGStorage {
void begin(bool enabled) {
  stats.enabled = enabled;
  FGCore::enableSamples(enabled);
  Serial.printf("[STORAGE] logging=%s (SD CS=5; file=/NEURO.PCAP)\n",enabled?"ON":"OFF");
}
void setEnabled(bool enabled) {
  stats.enabled = enabled;
  FGCore::enableSamples(enabled);
  if (!enabled) { FGPacketSample discard; while (FGCore::popSample(discard)) {} }
  Serial.printf("[STORAGE] logging=%s\n",enabled?"ON":"OFF");
}
bool enabled() { return stats.enabled; }
FGStorageStats snapshot() { return stats; }
void tick() {
  // Do not touch SPI on every iteration, or if logging disabled.
  if (!stats.enabled) return;
  const uint32_t now=millis();
  if (now-lastWrite < 2500) return;
  lastWrite = now;
  FGPacketSample batch[6];
  size_t n=0;
  while (n<6 && FGCore::popSample(batch[n])) ++n;
  if (!n) return;
  if (!writePending(batch,n)) {
    stats.droppedWhileOff += n;
    if ((uint32_t)(now-lastAttempt)>10000) {
      Serial.printf("[STORAGE] SD unavailable/write error; discarded=%lu\n",(unsigned long)stats.droppedWhileOff);
      lastAttempt=now;
    }
  } else {
    Serial.printf("[STORAGE] PCAP +%u total=%lu\n",(unsigned)n,(unsigned long)stats.saved);
  }
}
}
