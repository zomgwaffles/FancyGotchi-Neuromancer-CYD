// Read-only local status dashboard, explicit opt-in. No injection or internet.
#include "fg_web.h"
#include "fg_core.h"
#include "fg_storage.h"
#include <WiFi.h>
#include <WebServer.h>
#include <esp_wifi.h>

namespace {
constexpr char AP_NAME[] = "Neuromancer-CYD";
// Local-only demo password; change before using around untrusted devices.
constexpr char AP_PASSWORD[] = "neurodeck-2026";
WebServer server(80);
bool started = false;
bool routesReady = false;

void noCache() {
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("X-Content-Type-Options", "nosniff");
}
void sendJson() {
  const FGSnapshot s = FGCore::snapshot();
  const FGStorageStats d = FGStorage::snapshot();
  char response[540];
  snprintf(response, sizeof(response),
    "{\"version\":\"0.7\",\"mode\":\"fixed-channel\",\"channel\":%u,"
    "\"ap_active\":%u,\"ap_unique\":%u,\"stations_active\":%u,"
    "\"stations_unique\":%u,\"frames\":%lu,\"beacons\":%lu,"
    "\"data_frames\":%lu,\"eapol_observed\":%lu,\"queue_drops\":%lu,"
    "\"storage_enabled\":%s,\"storage_ok\":%s,\"pcap_saved\":%lu} ",
    (unsigned)s.channel,(unsigned)s.activeAPs,(unsigned)s.uniqueAPs,
    (unsigned)s.activeStations,(unsigned)s.uniqueStations,
    (unsigned long)s.frames,(unsigned long)s.beacons,(unsigned long)s.dataFrames,
    (unsigned long)s.eapolObserved,(unsigned long)s.dropped,
    d.enabled?"true":"false",d.present?"true":"false",(unsigned long)d.saved);
  noCache(); server.send(200, "application/json", response);
}
void sendPage() {
  static const char PAGE[] PROGMEM = R"HTML(<!doctype html><html lang="en"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>Neuromancer CYD</title><style>
body{font:16px ui-monospace,Consolas,monospace;background:#060c10;color:#b9f3f8;margin:0;padding:20px}
main{max-width:700px;margin:auto}h1{font-size:1.25rem;color:#19f1ef;border-bottom:1px solid #168a8b;padding-bottom:14px}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(170px,1fr));gap:12px}
article{border:1px solid #167d81;padding:15px}label{display:block;color:#91b8c1;font-size:.8rem}
strong{display:block;font-size:1.4rem;margin-top:8px;overflow-wrap:anywhere}
a{color:#19f1ef}small{color:#8ea9ae}
</style></head><body><main><h1>NEUROMANCER // CYD</h1><p>Read-only passive telemetry. Dashboard fixes radio to one channel.</p>
<div class="grid" id="stats"></div><p><small id="status">Loading...</small></p>
<p><a href="/json">JSON endpoint</a></p></main><script>
const titles={channel:'CHANNEL',ap_active:'ACTIVE AP',ap_unique:'UNIQUE AP',stations_active:'ACTIVE STATIONS',frames:'FRAMES',data_frames:'DATA FRAMES',eapol_observed:'EAPOL OBSERVED',pcap_saved:'PCAP RECORDS',queue_drops:'QUEUE DROPS'};
async function refresh(){try{const r=await fetch('/json',{cache:'no-store'});if(!r.ok)throw Error(r.status);const d=await r.json();
document.getElementById('stats').innerHTML=Object.entries(titles).map(([k,v])=>`<article><label>${v}</label><strong>${Number(d[k])||0}</strong></article>`).join('');
document.getElementById('status').textContent=`RADIO : ${d.mode} | LOG : ${d.storage_enabled?'ON':'OFF'} | SD : ${d.storage_ok?'OK':'--'} | Updated : ${new Date().toLocaleTimeString()}`;
}catch(e){document.getElementById('status').textContent='Dashboard disconnected: '+e.message}}
refresh();setInterval(refresh,3000);</script></body></html>)HTML";
  noCache(); server.send_P(200,"text/html",PAGE);
}
}
namespace FGWeb {
bool start() {
  if (started) return true;
  FGCore::setHopPaused(true);
  // Promiscuous observation is kept active; no TX attack routines.
  if (!WiFi.mode(WIFI_AP_STA) || !WiFi.softAP(AP_NAME, AP_PASSWORD, 1, false, 2)) {
    WiFi.softAPdisconnect(true); WiFi.mode(WIFI_STA);
    FGCore::setHopPaused(false);
    Serial.println("[WEB] start FAILED"); return false;
  }
  if (!routesReady) {
    server.on("/", HTTP_GET, sendPage);
    server.on("/json", HTTP_GET, sendJson);
    server.onNotFound([](){noCache();server.send(404,"text/plain","Not found");});
    routesReady=true;
  }
  server.begin(); started=true;
  Serial.printf("[WEB] AP ON ssid=%s ip=%s channel=1 (hopping paused)\n", AP_NAME,WiFi.softAPIP().toString().c_str());
  return true;
}
void stop(){
  if(!started)return;
  server.stop();WiFi.softAPdisconnect(true);WiFi.mode(WIFI_STA);
  started=false;FGCore::setHopPaused(false);
  Serial.println("[WEB] AP OFF; channel hopping resumed");
}
void tick(){if(started)server.handleClient();}
bool active(){return started;}
const char* address(){return "192.168.4.1";}
const char* ssid(){return AP_NAME;}
}
