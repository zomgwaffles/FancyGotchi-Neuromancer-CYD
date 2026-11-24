#include "fg_core.h"
#include <WiFi.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <cstring>

namespace {
constexpr uint8_t FIRST_CHANNEL = 1;
constexpr uint8_t LAST_CHANNEL = 11; // Conservative default; adapt to local regulations.
constexpr uint32_t HOP_MS = 250;
constexpr uint32_t ACTIVE_MS = 30000;
constexpr size_t MAX_APS = 128;
constexpr size_t MAX_STATIONS = 128;

struct RadioEvent {
  uint8_t kind; // 1 = AP beacon/probe response; 2 = station data frame; 3 = other frame
  uint8_t mac[6];
  int8_t rssi;
  uint8_t channel;
};
struct DeviceRecord { uint8_t mac[6]; uint32_t lastSeen; int8_t rssi; };
QueueHandle_t events = nullptr;
volatile uint32_t callbackDrops = 0;
DeviceRecord aps[MAX_APS] = {};
DeviceRecord stations[MAX_STATIONS] = {};
size_t apCount = 0, stationCount = 0;
uint32_t lastHop = 0;
uint32_t lastWindow = 0;
FGSnapshot stats;

bool validMac(const uint8_t* mac) {
  if (!mac || (mac[0] & 1)) return false; // exclude multicast/broadcast
  uint8_t accum = 0;
  for (int i=0; i<6; ++i) accum |= mac[i];
  return accum != 0;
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
  e.kind = 3;
  if (frameType == 0 && (subtype == 8 || subtype == 5)) {
    e.kind = 1;
    memcpy(e.mac, f + 16, 6); // BSSID
  } else if (frameType == 2 && (toDS != fromDS)) {
    e.kind = 2;
    // To-DS: sender (addr2); From-DS: receiver (addr1).
    memcpy(e.mac, f + (toDS ? 10 : 4), 6);
  }
  e.rssi = packet->rx_ctrl.rssi;
  e.channel = packet->rx_ctrl.channel;
  if (xQueueSend(events, &e, 0) != pdTRUE) ++callbackDrops;
}

bool addOrRefresh(DeviceRecord* list, size_t& count, size_t capacity,
                  const uint8_t* mac, int8_t rssi, uint32_t now) {
  if (!validMac(mac)) return false;
  for (size_t i=0; i<count; ++i) {
    if (memcmp(list[i].mac, mac, 6) == 0) {
      list[i].lastSeen = now;
      list[i].rssi = rssi;
      return false;
    }
  }
  if (count >= capacity) return false; // bounded tracking, no false unique increments
  memcpy(list[count].mac, mac, 6);
  list[count].lastSeen = now;
  list[count].rssi = rssi;
  ++count;
  return true;
}

uint16_t countActive(DeviceRecord* list, size_t count, uint32_t now) {
  uint16_t n = 0;
  for (size_t i=0; i<count; ++i)
    if ((uint32_t)(now - list[i].lastSeen) <= ACTIVE_MS) ++n;
  return n;
}
} // namespace

namespace FGCore {
bool begin() {
  WiFi.mode(WIFI_STA);
  WiFi.disconnect(false, false);
  events = xQueueCreate(96, sizeof(RadioEvent));
  if (!events) return false;
  wifi_promiscuous_filter_t filter{};
  filter.filter_mask = WIFI_PROMIS_FILTER_MASK_MGMT | WIFI_PROMIS_FILTER_MASK_DATA;
  if (esp_wifi_set_promiscuous(false) != ESP_OK ||
      esp_wifi_set_promiscuous_filter(&filter) != ESP_OK ||
      esp_wifi_set_promiscuous_rx_cb(&onPacket) != ESP_OK ||
      esp_wifi_set_channel(FIRST_CHANNEL, WIFI_SECOND_CHAN_NONE) != ESP_OK ||
      esp_wifi_set_promiscuous(true) != ESP_OK) {
    esp_wifi_set_promiscuous(false);
    vQueueDelete(events);
    events = nullptr;
    Serial.println("[CORE] radio initialization failed");
    return false;
  }
  stats.running = true;
  stats.channel = FIRST_CHANNEL;
  lastHop = millis();
  lastWindow = millis();
  Serial.println("[CORE] passive monitor ready; channels 1-11, hop=250ms");
  return true;
}

void tick() {
  if (!stats.running) return;
  const uint32_t now = millis();
  RadioEvent e;
  // Bounded loop keeps display responsive even if queue fills.
  for (int i=0; i<192 && xQueueReceive(events, &e, 0) == pdTRUE; ++i) {
    ++stats.frames;
    if (e.kind == 1) {
      ++stats.beacons;
      if (addOrRefresh(aps, apCount, MAX_APS, e.mac, e.rssi, now)) ++stats.newAPs;
    } else if (e.kind == 2) {
      addOrRefresh(stations, stationCount, MAX_STATIONS, e.mac, e.rssi, now);
    }
  }
  if ((uint32_t)(now - lastHop) >= HOP_MS) {
    const uint8_t next = stats.channel >= LAST_CHANNEL ? FIRST_CHANNEL : stats.channel + 1;
    if (esp_wifi_set_channel(next, WIFI_SECOND_CHAN_NONE) == ESP_OK) stats.channel = next;
    lastHop = now;
  }
  if ((uint32_t)(now - lastWindow) >= 1000) {
    stats.activeAPs = countActive(aps, apCount, now);
    stats.uniqueAPs = apCount;
    stats.activeStations = countActive(stations, stationCount, now);
    stats.uniqueStations = stationCount;
    stats.strongestRSSI = -100;
    for (size_t i=0; i<apCount; ++i) {
      if ((uint32_t)(now - aps[i].lastSeen) <= ACTIVE_MS && aps[i].rssi > stats.strongestRSSI)
        stats.strongestRSSI = aps[i].rssi;
    }
    stats.dropped = callbackDrops;
    lastWindow = now;
  }
}
FGSnapshot snapshot() { return stats; }
} // namespace FGCore
