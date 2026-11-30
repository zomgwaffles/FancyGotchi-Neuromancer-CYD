#include "fg_core.h"
#include "fg_dualcore.h"
#include "fg_runintel.h"
#include <WiFi.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <cstring>
#include <atomic>

namespace {
constexpr uint8_t FIRST_CHANNEL = 1;
constexpr uint8_t LAST_CHANNEL = 11; // Conservative default; adapt to local regulations.
uint16_t hopMs = 250;
uint16_t enabledChannels = 0x07FF;
uint8_t firstEnabledChannel(){for(uint8_t ch=1;ch<=11;++ch)if(enabledChannels&(1U<<(ch-1)))return ch;return 1;}
uint8_t nextEnabledChannel(uint8_t current){for(uint8_t n=1;n<=11;++n){uint8_t ch=(uint8_t)((current+n-1)%11+1);if(enabledChannels&(1U<<(ch-1)))return ch;}return firstEnabledChannel();}
bool radioHopPaused = false;
bool radioOffline=false;
constexpr uint32_t ACTIVE_MS = 30000;
constexpr size_t MAX_APS = 128;
constexpr size_t MAX_STATIONS = 128;

struct RadioEvent {
  uint32_t gpsEpoch;
  uint8_t kind;
  uint8_t managementSubtype=255; // 1 AP, 2 station, 3 other, 4 EAPOL
  uint8_t mac[6];
  int8_t rssi;
  uint8_t channel;
  uint8_t ssidLength;
  bool openNetwork;
  char ssid[33];
};
struct DeviceRecord { uint32_t runEpoch; uint32_t locationEpoch; uint32_t lastSeen; uint8_t mac[6]; int8_t rssi; uint8_t channel; char ssid[33]; };
struct StationRecord { uint32_t lastSeen; uint8_t mac[6]; int8_t rssi; uint8_t channel; };
static_assert(sizeof(StationRecord)==12,"Station cache must stay compact");
static void updateSSID(DeviceRecord& d,const char* ssid){if(ssid&&ssid[0]){strncpy(d.ssid,ssid,32);d.ssid[32]=0;}}
static void updateSSID(StationRecord&,const char*){}
QueueHandle_t events = nullptr;
volatile uint32_t callbackDrops = 0;
volatile uint32_t sampleDrops = 0;
volatile bool samplesEnabled = false;
std::atomic<uint32_t> gpsEpoch{0}; // odd = permitted, even = blocked
QueueHandle_t samples = nullptr;
QueueHandle_t discoveredAPs = nullptr;
volatile uint32_t persistenceDrops = 0;
DeviceRecord aps[MAX_APS] = {};
StationRecord stations[MAX_STATIONS] = {};
size_t apCount = 0, stationCount = 0;
uint32_t lastHop = 0;
uint32_t lastWindow = 0;
uint32_t apEvictions = 0;
FGSnapshot stats;
FGRFView rf{}, published{};
uint32_t rfAt=0,rfDwellAt=0,alertAt=0;
uint32_t alertCount=0;
uint8_t alertChannel=0;

bool validMac(const uint8_t* mac) {
  if (!mac || (mac[0] & 1)) return false; // exclude multicast/broadcast
  uint8_t accum = 0;
  for (int i=0; i<6; ++i) accum |= mac[i];
  return accum != 0;
}

// Only unprotected 802.11 data frames with an exact LLC/SNAP EAPOL EtherType.
// Reject truncated, encrypted and management frames; no substring matching.
bool IRAM_ATTR isEapolFrame(const uint8_t* f, uint16_t len) {
  if (len < 32 || ((f[0] >> 2) & 3) != 2 || (f[1] & 0x40)) return false;
  const uint8_t subtype = f[0] >> 4;
  if (subtype & 0x04) return false; // null-function data: no payload
  uint16_t header = 24;
  if ((f[1] & 3) == 3) header += 6; // 4 address
  if (subtype & 0x08) header += 2; // QoS control
  if ((f[1] & 0x80) && (subtype & 0x08)) header += 4; // HT control
  if (len < header + 8) return false;
  const uint8_t* llc = f + header;
  return llc[0] == 0xAA && llc[1] == 0xAA && llc[2] == 0x03 &&
         llc[3] == 0 && llc[4] == 0 && llc[5] == 0 &&
         llc[6] == 0x88 && llc[7] == 0x8E;
}
void IRAM_ATTR onPacket(void* buffer, wifi_promiscuous_pkt_type_t type) {
  if (!events || !buffer) return;
  if (type != WIFI_PKT_MGMT && type != WIFI_PKT_DATA) return;
  auto* packet = static_cast<wifi_promiscuous_pkt_t*>(buffer);
  const uint16_t length = packet->rx_ctrl.sig_len;
  if (length < 24) return;
  const uint8_t* f = packet->payload;
  const uint8_t frameType = (f[0] >> 2) & 0x03;
  const uint8_t subtype = f[0] >> 4;
  const bool toDS = (f[1] & 1) != 0;
  const bool fromDS = (f[1] & 2) != 0;
  RadioEvent e{};
  e.gpsEpoch=gpsEpoch.load();
  e.kind = 3;
  if(frameType==0)e.managementSubtype=subtype;
  const bool observedEapol = type == WIFI_PKT_DATA && isEapolFrame(f, length);
  if (observedEapol) {
    e.kind = 4;
    if (samplesEnabled && samples && (e.gpsEpoch&1U)) {
      FGPacketSample sample{};
      sample.gpsEpoch=e.gpsEpoch;
      sample.uptimeMs = millis();
      sample.originalLength = length;
      sample.savedLength = length < FG_CAPTURE_SNAPLEN ? length : FG_CAPTURE_SNAPLEN;
      sample.rssi = packet->rx_ctrl.rssi;
      sample.channel = packet->rx_ctrl.channel;
      memcpy(sample.frame, f, sample.savedLength);
      if (gpsEpoch.load()==e.gpsEpoch && xQueueSend(samples, &sample, 0) != pdTRUE) ++sampleDrops;
    }
  }
  if (!observedEapol && frameType == 0 && (subtype == 8 || subtype == 5)) {
    e.kind = 1;
    memcpy(e.mac, f + 16, 6); // BSSID
    // Beacon/probe response capability privacy bit, plus security IE check.
    if(length >= 40 && !(f[34] & 0x10)) {
      e.openNetwork = true;
      const uint8_t* p=f+36; const uint8_t* end=f+length-4;
      while(p+2<=end){
        const uint8_t n=p[1];
        if((size_t)(end-p)<(size_t)n+2){e.openNetwork=false;break;}
        if(p[0]==48 || (p[0]==221 && n>=4 && p[2]==0 && p[3]==0x50 && p[4]==0xF2 && p[5]==1)) e.openNetwork=false;
        p+=n+2;
      }
      if(p!=end)e.openNetwork=false;
    }
  } else if (!observedEapol && frameType == 2 && (toDS != fromDS)) {
    e.kind = 2;
    // To-DS: sender (addr2); From-DS: receiver (addr1).
    memcpy(e.mac, f + (toDS ? 10 : 4), 6);
  }
  // Copy only bounded SSID information from beacon/probe-response elements.
  // No frame payload is retained in the queue.
  if (e.kind == 1 && length > 38) {
    const uint8_t* ie = f + 36;
    const uint8_t* end = f + length;
    while (ie + 2 <= end) {
      const uint8_t tag = ie[0], n = ie[1];
      if ((size_t)(end - ie) < (size_t)n + 2) break;
      if (tag == 0 && n > 0) {
        e.ssidLength = n > 32 ? 32 : n;
        for (uint8_t j = 0; j < e.ssidLength; ++j) {
          uint8_t x = ie[2+j];
          e.ssid[j] = (x >= 32 && x <= 126) ? (char)x : '_';
        }
        e.ssid[e.ssidLength] = 0;
        break;
      }
      ie += (size_t)n + 2;
    }
  }
  e.rssi = packet->rx_ctrl.rssi;
  e.channel = packet->rx_ctrl.channel;
  if (xQueueSend(events, &e, 0) != pdTRUE) ++callbackDrops;
}

template<typename Record>
bool addOrRefresh(Record* list, size_t& count, size_t capacity,
                  const uint8_t* mac, int8_t rssi, uint32_t now,
                  uint8_t channel, const char* ssid = nullptr) {
  if (!validMac(mac)) return false;
  for (size_t i=0; i<count; ++i) {
    if (memcmp(list[i].mac, mac, 6) == 0) {
      list[i].lastSeen = now;
      list[i].rssi = rssi;
      list[i].channel = channel;
      updateSSID(list[i],ssid);
      return false;
    }
  }
  // Bounded cache, NOT a permanent discovery limit. Replace the least-recently
  // seen entry when full, so later APs remain visible on long drives.
  // The caller continues to receive 'new to cache', not globally unique APs.
  size_t slot = count;
  if (count >= capacity) {
    slot = 0;
    uint32_t oldestAge = 0;
    for (size_t i = 0; i < count; ++i) {
      const uint32_t age = (uint32_t)(now - list[i].lastSeen);
      if (i == 0 || age > oldestAge) { oldestAge = age; slot = i; }
    }
    if (static_cast<const void*>(list) == static_cast<const void*>(aps)) {
      ++apEvictions;
      if (apEvictions == 1 || (apEvictions % 32) == 0)
        Serial.printf("[CORE] AP cache recycled=%lu slots=%u; scanner continues\n",
                      (unsigned long)apEvictions, (unsigned)capacity);
    }
  } else {
    ++count;
  }
  Record& dst = list[slot];
  memset(&dst, 0, sizeof(dst)); // Never carry a previous SSID into a reused slot.
  memcpy(dst.mac, mac, 6);
  dst.lastSeen = now;
  dst.rssi = rssi;
  dst.channel = channel;
  updateSSID(dst,ssid);
  return true;
}

template<typename Record>
uint16_t countActive(Record* list, size_t count, uint32_t now) {
  uint16_t n = 0;
  for (size_t i=0; i<count; ++i)
    if ((uint32_t)(now - list[i].lastSeen) <= ACTIVE_MS) ++n;
  return n;
}
} // namespace

namespace FGCore {
size_t copyAccessPoints(FGAccessPoint* out, size_t capacity, bool activeOnly, bool locationOnly) {
  if (!out || capacity == 0) return 0;
  // Insert candidates in descending signal strength; predictable work for <=128 APs.
  size_t filled = 0;
  const uint32_t now = millis();
  for (size_t i = 0; i < apCount; ++i) {
    const DeviceRecord& ap = aps[i];
    if(locationOnly && (!(gpsEpoch.load()&1U)||ap.locationEpoch!=gpsEpoch.load()))continue;
    const uint32_t age = (uint32_t)(now - ap.lastSeen);
    const bool active = age <= ACTIVE_MS;
    if (activeOnly && !active) continue;
    size_t pos = 0;
    while (pos < filled && out[pos].rssi >= ap.rssi) ++pos;
    if (pos >= capacity) continue;
    const size_t limit = filled < capacity ? filled : capacity - 1;
    for (size_t j = limit; j > pos; --j) out[j] = out[j-1];
    FGAccessPoint& record = out[pos];
    memcpy(record.bssid, ap.mac, 6);
    strncpy(record.ssid, ap.ssid, 32);
    record.ssid[32] = 0;
    record.rssi = ap.rssi;
    record.channel = ap.channel;
    record.ageSeconds = age / 1000UL;
    record.active = active;
    if (filled < capacity) ++filled;
  }
  return filled;
}
void enableSamples(bool enabled) { samplesEnabled = enabled; }
void setGpsLoggingAllowed(bool allowed){
  const uint32_t old=gpsEpoch.load();
  if(bool(old&1U)==allowed)return;
  gpsEpoch.store(old+1);
  // Only location-dependent packet samples are invalidated. Keep live inventory and AP queue.
  if(samples)xQueueReset(samples);
}
bool peekDiscoveredAP(FGAccessPoint& out) {
  return discoveredAPs && xQueuePeek(discoveredAPs, &out, 0) == pdTRUE;
}
void consumeDiscoveredAP() {
  FGAccessPoint ignored;
  if (discoveredAPs) xQueueReceive(discoveredAPs, &ignored, 0);
}
bool popSample(FGPacketSample& out) {
  if(!samples)return false;
  for(unsigned i=0;i<12 && xQueueReceive(samples,&out,0)==pdTRUE;++i){
    if(out.gpsEpoch==gpsEpoch.load() && (out.gpsEpoch&1U))return true;
  }
  return false;
}
bool begin() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false, false);
  events = xQueueCreate(96, sizeof(RadioEvent));
  if (!events) return false;
  samples = xQueueCreate(12, sizeof(FGPacketSample));
  if (!samples) { vQueueDelete(events); events=nullptr; return false; }
  discoveredAPs = xQueueCreate(96, sizeof(FGAccessPoint));
  if (!discoveredAPs) { vQueueDelete(events); vQueueDelete(samples); events=nullptr; samples=nullptr; return false; }
  wifi_promiscuous_filter_t filter{};
  filter.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA;
  if (esp_wifi_set_promiscuous(false) != ESP_OK ||
      esp_wifi_set_promiscuous_filter(&filter) != ESP_OK ||
      esp_wifi_set_promiscuous_rx_cb(&onPacket) != ESP_OK ||
      esp_wifi_set_channel(firstEnabledChannel(), WIFI_SECOND_CHAN_NONE) != ESP_OK ||
      esp_wifi_set_promiscuous(true) != ESP_OK) {
    esp_wifi_set_promiscuous(false);
    vQueueDelete(events);
    vQueueDelete(samples);
    samples = nullptr;
    events = nullptr;
    vQueueDelete(discoveredAPs); discoveredAPs=nullptr;
    Serial.println("[CORE] radio initialization failed");
    return false;
  }
  stats.running = true;
  stats.channel = firstEnabledChannel();
  lastHop = millis();
  lastWindow = millis();
  rfAt=rfDwellAt=lastWindow;
  Serial.println("[CORE] passive monitor ready; channels 1-11, hop=250ms");
  return true;
}

void tick() {
  if (!stats.running || radioOffline) return;
  const uint32_t now = millis();
  if(!radioHopPaused && stats.channel>=1 && stats.channel<=11)rf.channel[stats.channel-1].dwellMs+=now-rfDwellAt;
  rfDwellAt=now;
  RadioEvent e;
  // Bounded loop keeps display responsive even if queue fills.
  for (int i=0; i<192 && xQueueReceive(events, &e, 0) == pdTRUE; ++i) {

    ++stats.frames;
    if(!radioHopPaused && e.channel>=1 && e.channel<=11){
      auto& c=rf.channel[e.channel-1];++c.frames;c.rssiSum+=e.rssi;
      if(e.managementSubtype==8)++c.beacons;
      if(e.managementSubtype==4 || e.managementSubtype==5)++c.probes;
      if(e.managementSubtype==10 || e.managementSubtype==12)++c.disconnects;
    }
    if (e.kind == 1) {
      ++stats.beacons;
      if (addOrRefresh(aps, apCount, MAX_APS, e.mac, e.rssi, now, e.channel, e.ssid)) {
        ++stats.newAPs;
        ++stats.discoveries;
        // Only the main loop queues persistent observations. No SD writes
        // or heap allocation occur in the Wi-Fi callback.
        FGAccessPoint seen{};
        memcpy(seen.bssid, e.mac, 6);
        strncpy(seen.ssid, e.ssid, 32);
        seen.rssi=e.rssi; seen.channel=e.channel; seen.openNetwork=e.openNetwork;
        if (!discoveredAPs || xQueueSend(discoveredAPs, &seen, 0)!=pdTRUE)
          ++persistenceDrops;
      }
      if(validMac(e.mac)){
        const uint32_t epoch=FGRunIntel::epoch();
        for(size_t j=0;j<apCount;++j)if(!memcmp(aps[j].mac,e.mac,6)){
          aps[j].locationEpoch=e.gpsEpoch;
          if(epoch && aps[j].runEpoch!=epoch && FGRunIntel::observeWiFi(e.mac))aps[j].runEpoch=epoch;
          break;
        }
      }
      // Probe responses and beacons share the AP metadata path.
    } else if (e.kind == 4) {
      ++stats.eapolObserved;
      ++stats.dataFrames;
    } else if (e.kind == 2) {
      ++stats.dataFrames;
      addOrRefresh(stations, stationCount, MAX_STATIONS, e.mac, e.rssi, now, e.channel);
    }
  }
  if(!radioHopPaused && now-rfAt>=10000UL){
    rf.elapsedMs=now-rfAt;
    for(unsigned i=0;i<11;++i)if(rf.channel[i].disconnects>=20 && rf.channel[i].dwellMs>=100){
      if(!alertCount || now-alertAt>=60000UL){++alertCount;alertAt=now;alertChannel=i+1;Serial.printf("[ICE WATCH] disconnect burst CH=%u count=%lu (not proof of attack)\n",alertChannel,(unsigned long)rf.channel[i].disconnects);}
    }
    rf.alerts=alertCount;rf.lastAlertMs=alertAt;published=rf;rf=FGRFView{};rfAt=now;
  }
  if (!radioHopPaused && (uint32_t)(now - lastHop) >= hopMs) {
    const uint8_t next = nextEnabledChannel(stats.channel);
    if (esp_wifi_set_channel(next, WIFI_SECOND_CHAN_NONE) == ESP_OK) stats.channel = next;
    lastHop = now;
  }
  if ((uint32_t)(now - lastWindow) >= 1000) {
    stats.activeAPs = countActive(aps, apCount, now);
    // Union the local live cache with the current authenticated remote survey.
    // Do not overwrite local observation timing or feed remote records into CSV.
    const auto remote=FGDualCore::surveyStatus();
    uint16_t extra=0;bool coherent=true;
    if(remote.fresh && remote.ageMs<=ACTIVE_MS){
      for(uint16_t i=0;i<remote.count;++i){
        DualAP ap{};
        if(!FGDualCore::surveyRecord(remote.epoch,remote.seq,i,ap)){coherent=false;break;}
        bool local=false;
        for(size_t j=0;j<apCount;++j)
          if(uint32_t(now-aps[j].lastSeen)<=ACTIVE_MS&&!memcmp(aps[j].mac,ap.bssid,6)){local=true;break;}
        if(!local)++extra;
      }
      if(coherent)stats.activeAPs+=extra;
    }
    stats.uniqueAPs = apCount; // Current cache entries (max 128), NOT session-wide unique BSSIDs.
    stats.activeStations = countActive(stations, stationCount, now);
    stats.uniqueStations = stationCount;
    stats.strongestRSSI = -100;
    stats.strongestSSID[0] = 0;
    stats.strongestChannel = 0;
    for (size_t i=0; i<apCount; ++i) {
      if ((uint32_t)(now - aps[i].lastSeen) <= ACTIVE_MS && aps[i].rssi > stats.strongestRSSI) {
        stats.strongestRSSI = aps[i].rssi;
        stats.strongestChannel = aps[i].channel;
        strncpy(stats.strongestSSID, aps[i].ssid, 32);
        stats.strongestSSID[32] = 0;
      }
    }
    stats.dropped = callbackDrops;
    stats.sampleDrops = sampleDrops;
    stats.apPersistenceDrops = persistenceDrops;
    lastWindow = now;
  }
}
void setChannelMask(uint16_t mask) {
  mask &= 0x07FF;
  if(!mask)return;
  enabledChannels=mask;
  if(stats.running && !radioHopPaused && !(mask&(1U<<(stats.channel-1)))){
    const uint8_t ch=firstEnabledChannel();
    if(esp_wifi_set_channel(ch,WIFI_SECOND_CHAN_NONE)==ESP_OK)stats.channel=ch;
  }
  Serial.printf("[CORE] channel mask=0x%03X\\n",(unsigned)enabledChannels);
}
uint16_t channelMask(){return enabledChannels;}
void setHopInterval(uint16_t ms) { hopMs = (ms == 100 || ms == 150 || ms == 500 || ms == 750) ? ms : 250; Serial.printf("[CORE] hop=%ums\n", hopMs); }
uint16_t hopInterval() { return hopMs; }
FGRFView rfView(){auto v=published;v.paused=radioHopPaused || radioOffline;return v;}
bool offline(){return radioOffline;}
bool setOffline(bool off){
  if(off==radioOffline)return true;
  if(!stats.running)return false;
  if(esp_wifi_set_promiscuous(!off)!=ESP_OK)return false;
  radioOffline=off;setHopPaused(off);
  if(events)xQueueReset(events);
  if(samples)xQueueReset(samples);
  apCount=stationCount=0;stats.activeAPs=stats.activeStations=0;
  Serial.printf("[CORE] passive monitor %s\n",off?"OFFLINE":"ONLINE");return true;
}
void setHopPaused(bool paused) { radioHopPaused = paused; lastHop = millis();rf=FGRFView{};rfAt=rfDwellAt=lastHop;
  if (!paused && esp_wifi_set_channel(firstEnabledChannel(), WIFI_SECOND_CHAN_NONE)==ESP_OK) stats.channel=firstEnabledChannel(); Serial.printf("[CORE] hopping %s\n",paused ? "PAUSED" : "RESUMED"); }
bool hopPaused() { return radioHopPaused; }
FGSnapshot snapshot() { return stats; }
} // namespace FGCore
