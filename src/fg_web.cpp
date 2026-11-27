// Read-only local status dashboard, explicit opt-in. No injection or internet.
#include "fg_web.h"
#include "fg_core.h"
#include "fg_storage.h"
#include "fg_deck.h"
#include "fg_clock.h"
#include "fg_apdb.h"
#include "fg_files.h"
#include "fg_upload.h"
#include "fg_gps.h"
#include "fg_wardrive.h"
#include "fg_behavior.h"
#include <esp_system.h>
#include <WiFi.h>
#include <WebServer.h>
#include <esp_wifi.h>

namespace {
constexpr char AP_NAME[] = "GRID-RUNNER";
// Local-only demo password; change before using around untrusted devices.
char AP_PASSWORD[17]={};
WebServer server(80);
bool started = false;
bool routesReady = false;

bool authorized(){if(server.authenticate("case",AP_PASSWORD))return true;server.requestAuthentication();return false;}
void noCache() {
  server.sendHeader("Cache-Control", "no-store");
  server.sendHeader("X-Content-Type-Options", "nosniff");
}
void sendJson() {
  if(!authorized())return;
  const FGSnapshot s = FGCore::snapshot();
  const FGStorageStats d = FGStorage::snapshot();
  char response[540];
  snprintf(response, sizeof(response),
    "{\"version\":\"0.17\",\"mode\":\"command-link\",\"channel\":%u,"
    "\"ap_active\":%u,\"ap_unique\":%u,\"stations_active\":%u,"
    "\"stations_unique\":%u,\"frames\":%lu,\"beacons\":%lu,"
    "\"data_frames\":%lu,\"eapol_observed\":%lu,\"queue_drops\":%lu,"
    "\"storage_enabled\":%s,\"storage_ok\":%s,\"pcap_saved\":%lu} ",
    (unsigned)s.channel,(unsigned)s.activeAPs,(unsigned)s.uniqueAPs,
    (unsigned)s.activeStations,(unsigned)s.uniqueStations,
    (unsigned long)s.frames,(unsigned long)s.beacons,(unsigned long)s.dataFrames,
    (unsigned long)s.eapolObserved,(unsigned long)s.dropped,
    d.enabled?"true":"false",d.present?"true":"false",(unsigned long)d.saved);
  String out=response;
  out.trim();
  if (out.endsWith("}")) out.remove(out.length()-1);
  out+=F(",\"deck_name\":");
  // Only allow uppercase ASCII alphanumerics and -_.@ at input layer.
  out+='"'; out+=FGDeck::name(); out+='"';
  out+=F(",\"operator_name\":\"");out+=FGDeck::operatorName();out+=F("\"");
  out+=F(",\"ap_sd_unique\":");out+=String(FGAPDB::status().uniqueCommitted);
  out+=F(",\"ap_sd_errors\":");out+=String(FGAPDB::status().ioErrors);
  out+=F(",\"pcap_attempts\":");out+=String(d.attempts);
  out+=F(",\"pcap_errors\":");out+=String(d.errors);
  out+=F(",\"pcap_retries\":");out+=String(d.retries);
  out+=F(",\"pcap_blocked\":");out+=(d.blocked?"true":"false");
  out+=F(",\"pcap_discarded\":");out+=String(d.droppedWhileOff);
  out+=F(",\"pcap_sample_drops\":");out+=String(s.sampleDrops);
  const auto fs=FGFiles::snapshot();
  out+=F(",\"sd_free_mb\":");
  if(fs.present)out+=String((unsigned long)((fs.cardBytes>=fs.usedBytes?(fs.cardBytes-fs.usedBytes):0)/1048576ULL));
  else out+=F("null");
  out+=F(",\"clock\":\"");char clockText[9];FGClock::text(clockText);out+=clockText;out+=F("\"");
  out+=F(",\"uptime_s\":"); out+=String(FGDeck::uptimeSeconds());
  out+=F(",\"chip_temp_c\":");
  if(FGDeck::temperatureAvailable()) out+=String(FGDeck::temperatureC(),1);
  else out+=F("null");
  const auto db=FGAPDB::status();
  const auto run=FGWardrive::status();
  out+=F(",\"intel_ready\":");out+=(db.intelReady?"true":"false");
  out+=F(",\"intel_levels\":[");
  for(unsigned i=0;i<5;++i){if(i)out+=',';out+=String(db.intelLevels[i]);}
  out+=F("],\"gps_fix\":");out+=(FGGps::hasFreshFix()?"true":"false");
  out+=F(",\"gps_satellites\":");out+=String(FGGps::snapshot().satellites);
  out+=F(",\"lifetime_runs\":");out+=String(run.lifetimeRuns);
  out+='}';
  noCache(); server.send(200, "application/json", out);
}
void appendEscapedJson(String& target, const char* src) {
  target += '"';
  for (const unsigned char* p = (const unsigned char*)src; *p; ++p) {
    const uint8_t c = *p;
    if (c == '"' || c == '\\') { target += '\\'; target += (char)c; }
    else if (c < 32) { char escape[7]; snprintf(escape,sizeof(escape),"\\u%04x",(unsigned)c); target += escape; }
    else target += (char)c;
  }
  target += '"';
}
void sendAPs() {
  if(!authorized())return;
  constexpr size_t LIMIT = 16;
  FGAccessPoint aps[LIMIT];
  const size_t count = FGCore::copyAccessPoints(aps, LIMIT, true);
  // The radio's registry holds up to 128 APs; the dashboard displays the
  // 16 strongest recently seen entries rather than pretending it's exhaustive.
  String response;
  response.reserve(2000);
  response += F("{\"limit\":16,\"active_only\":true,\"aps\":[");
  for (size_t i=0; i<count; ++i) {
    if (i) response += ',';
    char bssid[18];
    snprintf(bssid,sizeof(bssid),"%02X:%02X:%02X:%02X:%02X:%02X",
      aps[i].bssid[0],aps[i].bssid[1],aps[i].bssid[2],
      aps[i].bssid[3],aps[i].bssid[4],aps[i].bssid[5]);
    response += F("{\"ssid\":");
    appendEscapedJson(response,aps[i].ssid[0]?aps[i].ssid:"(hidden)");
    response += F(",\"bssid\":");
    appendEscapedJson(response,bssid);
    char details[90];
    snprintf(details,sizeof(details),",\"rssi\":%d,\"channel\":%u,\"age_s\":%lu}",
      (int)aps[i].rssi,(unsigned)aps[i].channel,(unsigned long)aps[i].ageSeconds);
    response += details;
  }
  response += F("]}");
  noCache(); server.send(200,"application/json; charset=utf-8",response);
}
void sendFiles() {
  if(!authorized())return;
  const auto s=FGFiles::snapshot();
  String json;
  json.reserve(1600);
  json += F("{\"sd_ready\":");json+=(s.present?"true":"false");
  json += F(",\"listed\":");json+=String(s.count);
  json += F(",\"truncated\":");json+=(s.more?"true":"false");
  json += F(",\"files\":[");
  for(uint8_t i=0;i<s.count;i++) {
    FGFiles::Entry entry{};if(!FGFiles::at(i,entry))continue;
    if(i)json+=',';
    json+=F("{\"name\":");appendEscapedJson(json,entry.name);
    json+=F(",\"bytes\":");json+=String(entry.bytes);json+='}';
  }
  json+=F("]}");
  noCache();server.send(200,"application/json",json);
}
void sendDatabase(){
  if(!authorized())return;
  const String arg=server.arg("offset");
  if(arg.length()>10){server.send(400,"text/plain","Invalid offset");return;}
  for(size_t i=0;i<arg.length();++i)if(arg[i]<'0'||arg[i]>'9'){server.send(400,"text/plain","Invalid offset");return;}
  const uint32_t offset=strtoul(arg.c_str(),nullptr,10);
  FGAPDB::BrowserRow rows[20];size_t count=0;uint32_t total=0;
  if(!FGAPDB::browse(offset,rows,20,count,total)){server.send(503,"text/plain","Database unavailable");return;}
  String out;out.reserve(3000);
  out+=F("{\"total\":");out+=String(total);out+=F(",\"offset\":");out+=String(offset);out+=F(",\"aps\":[");
  for(size_t i=0;i<count;++i){
    if(i)out+=',';
    out+=F("{\"ssid\":");appendEscapedJson(out,rows[i].ssid);
    char details[100];
    snprintf(details,sizeof(details),",\"channel\":%u,\"rssi\":%d,\"level\":%u}",(unsigned)rows[i].channel,(int)rows[i].rssi,(unsigned)rows[i].level);
    out+=details;
  }
  out+=F("]}");noCache();server.send(200,"application/json",out);
}
void sendPage() {
  if(!authorized())return;
  static const char PAGE[] PROGMEM = R"HTML(<!doctype html><html lang="en"><head>
<meta charset="utf-8"><meta name="viewport" content="width=device-width, initial-scale=1">
<title>GRID RUNNER // COMMAND LINK</title><style>
body{font:16px ui-monospace,Consolas,monospace;background:#060c10;color:#b9f3f8;margin:0;padding:20px}
main{max-width:700px;margin:auto}h1{font-size:1.25rem;color:#19f1ef;border-bottom:1px solid #168a8b;padding-bottom:14px}
.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(170px,1fr));gap:12px}
article{border:1px solid #167d81;padding:15px}label{display:block;color:#91b8c1;font-size:.8rem}
strong{display:block;font-size:1.4rem;margin-top:8px;overflow-wrap:anywhere}
a{color:#19f1ef}input,button{font:inherit;background:#07191e;border:1px solid #19f1ef;color:#b9f3f8;padding:8px;margin:8px 0}button{cursor:pointer}small{color:#8ea9ae}h2{font-size:1rem;color:#19f1ef;margin-top:30px}
.scroll{overflow-x:auto}table{width:100%;border-collapse:collapse;font-size:.82rem}
th,td{border-bottom:1px solid #14505a;text-align:left;padding:9px 6px;white-space:nowrap}
th{color:#6ec6cf}td:first-child{max-width:180px;overflow:hidden;text-overflow:ellipsis}
</style></head><body><main><h1>GRID RUNNER // COMMAND LINK</h1><p>Passive telemetry; operator and deck identity configuration. Radio scanning is paused during COMMAND LINK.</p>
<section><label for="deck">DECK NAME (1–16 UPPERCASE A-Z, 0-9, - _ . @)</label>
<input id="deck" maxlength="16" value="CASE" autocomplete="off">
<button id="saveDeck" type="button">SAVE DECK</button> <small id="deckResult"></small>
<label for="operator">OPERATOR (1–16 UPPERCASE A-Z, 0-9, - _ . @)</label>
<input id="operator" maxlength="16" value="OPERATOR" autocomplete="off">
<button id="saveOperator" type="button">SAVE OPERATOR</button> <small id="operatorResult"></small></section>
<p><button id="syncClock" type="button">SET CYD CLOCK FROM PHONE</button> <small id="clockResult"></small></p>
<h2>WDGWARS // MANUAL UPLOAD</h2><p>Configure your Wi-Fi network and API key. Credentials remain on this CYD.</p><input id="wifiSsid" placeholder="Wi-Fi SSID" maxlength="32"><input id="wifiPass" type="password" placeholder="Wi-Fi password" maxlength="63"><input id="wdgKey" type="password" placeholder="WDGWars API key" maxlength="256"><button id="saveUpload" type="button">SAVE UPLOAD SETTINGS</button><small id="uploadStatus"></small><p>Choose a completed NEURO CSV from the device Capture Files screen, then enter its exact filename below.</p><select id="uploadFile"></select><button id="refreshUploadFiles" type="button">REFRESH FILES</button><button id="sendUpload" type="button">UPLOAD SELECTED CSV</button><small id="uploadResult"></small><div class="grid" id="stats"></div><p><small id="status">Loading...</small></p>
<h2>AP INTEL // DATABASE</h2><p id="intel"></p><input id="filter" placeholder="Filter current page"><button id="prev">PREV</button><button id="next">NEXT</button><small id="dbstatus"></small><div class="scroll"><table><thead><tr><th>SSID</th><th>CH</th><th>RSSI</th><th>LEVEL</th></tr></thead><tbody id="dbrows"></tbody></table></div><h2>AP INTELLIGENCE // RECENT CACHE</h2>
<p><small>Recently observed APs (last 30s). Single-channel view while WEB is active.</small></p>
<div class="scroll"><table><thead><tr><th>SSID</th><th>BSSID</th><th>CH</th><th>RSSI</th><th>AGE</th></tr></thead>
<tbody id="aprows"><tr><td colspan="5">Loading...</td></tr></tbody></table></div>
<p><a href="/aps">AP JSON</a> &nbsp; <a href="/json">Telemetry JSON</a> &nbsp; <a href="/files">Capture file inventory (read-only)</a></p>
<p><a href="/json">JSON endpoint</a></p></main><script>
// Use textContent rather than innerHTML for untrusted SSID strings.
function cell(row,value){const td=document.createElement('td');td.textContent=String(value);row.appendChild(td)}
async function refreshAPs(){try{const r=await fetch('/aps',{cache:'no-store'});if(!r.ok)throw Error(r.status);
const d=await r.json(),body=document.getElementById('aprows');body.replaceChildren();
if(!d.aps.length){const tr=document.createElement('tr');cell(tr,'No APs observed on this channel yet');body.appendChild(tr);return}
for(const ap of d.aps){const tr=document.createElement('tr');
[ap.ssid,ap.bssid,ap.channel,ap.rssi+' dBm',ap.age_s+'s'].forEach(v=>cell(tr,v));body.appendChild(tr)}
}catch(e){document.getElementById('aprows').textContent='AP data unavailable: '+e.message}}
let dbOffset=0,dbData=[];
function paintDb(){const body=document.getElementById('dbrows');body.replaceChildren();const q=document.getElementById('filter').value.toLowerCase();for(const ap of dbData){if(!ap.ssid.toLowerCase().includes(q))continue;const tr=document.createElement('tr');[ap.ssid,ap.channel,ap.rssi,'L'+ap.level].forEach(v=>cell(tr,v));body.appendChild(tr)}}
async function loadDb(){try{const r=await fetch('/database?offset='+dbOffset);if(!r.ok)throw Error(r.status);const d=await r.json();dbData=d.aps;paintDb();document.getElementById('dbstatus').textContent=(dbData.length?dbOffset+1:0)+'–'+(dbOffset+dbData.length)+' / '+d.total;document.getElementById('prev').disabled=dbOffset===0;document.getElementById('next').disabled=dbOffset+20>=d.total;}catch(e){document.getElementById('dbstatus').textContent='Database unavailable: '+e.message}}
document.getElementById('filter').oninput=paintDb;
document.getElementById('prev').onclick=()=>{dbOffset=Math.max(0,dbOffset-20);loadDb()};
document.getElementById('next').onclick=()=>{dbOffset+=20;loadDb()};
loadDb();
let firstDeckLoad=true;
async function saveDeck(){const d=document.getElementById('deckResult');const n=document.getElementById('deck').value;
try{const r=await fetch('/deck',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({name:n})});
if(!r.ok)throw Error((await r.text())||r.status);d.textContent='SAVED';}catch(e){d.textContent='ERROR: '+e.message}}
document.getElementById('saveDeck').addEventListener('click',saveDeck);
async function saveOperator(){const d=document.getElementById('operatorResult');const n=document.getElementById('operator').value;
try{const r=await fetch('/operator',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},body:new URLSearchParams({name:n})});
if(!r.ok)throw Error((await r.text())||r.status);d.textContent='SAVED';}catch(e){d.textContent='ERROR: '+e.message}}
document.getElementById('saveOperator').addEventListener('click',saveOperator);
document.getElementById('syncClock').addEventListener('click',async()=>{
const n=new Date();const p=new URLSearchParams({h:n.getHours(),m:n.getMinutes(),s:n.getSeconds()});
try{const r=await fetch('/clock',{method:'POST',body:p});if(!r.ok)throw Error(await r.text());
document.getElementById('clockResult').textContent='SYNCED (NO RTC)';}
catch(e){document.getElementById('clockResult').textContent='ERROR '+e.message;}});
document.getElementById("saveUpload").addEventListener("click",async()=>{const p=new URLSearchParams({ssid:document.getElementById("wifiSsid").value,password:document.getElementById("wifiPass").value,key:document.getElementById("wdgKey").value});const r=await fetch("/upload/config",{method:"POST",body:p});document.getElementById("uploadStatus").textContent=await r.text();});
async function refreshUploadFiles(){
 const select=document.getElementById("uploadFile");select.replaceChildren();
 try{const r=await fetch("/files",{cache:"no-store"});const d=await r.json();
 for(const item of d.files){if(!/^NEURO[0-9]+\\.CSV$/i.test(item.name))continue;
 const o=document.createElement("option");o.value=item.name;o.textContent=item.name+" ("+item.bytes+" bytes)";select.appendChild(o);}
 }catch(e){document.getElementById("uploadResult").textContent="FILE LIST ERROR";}
}
document.getElementById("refreshUploadFiles").addEventListener("click",refreshUploadFiles);
refreshUploadFiles();
document.getElementById("sendUpload").addEventListener("click",async()=>{if(!confirm("Upload this completed CSV to WDGWars?"))return;const p=new URLSearchParams({filename:document.getElementById("uploadFile").value});const r=await fetch("/upload/send",{method:"POST",body:p});document.getElementById("uploadResult").textContent=await r.text();});
const titles={ap_sd_unique:'SD UNIQUE AP',ap_sd_errors:'SD AP ERRORS',uptime_s:'UPTIME (S)',chip_temp_c:'CHIP TEMP C',channel:'CHANNEL',ap_active:'ACTIVE AP',ap_unique:'UNIQUE AP',stations_active:'ACTIVE STATIONS',frames:'FRAMES',data_frames:'DATA FRAMES',eapol_observed:'EAPOL OBSERVED',pcap_saved:'PCAP RECORDS',pcap_attempts:'PCAP ATTEMPTS',pcap_errors:'PCAP ERRORS',pcap_retries:'PCAP RETRIES',pcap_discarded:'PCAP DISCARDED',pcap_sample_drops:'PCAP QUEUE DROPS',sd_free_mb:'SD FREE MB',queue_drops:'QUEUE DROPS'};
async function refresh(){try{const r=await fetch('/json',{cache:'no-store'});if(!r.ok)throw Error(r.status);const d=await r.json();
document.getElementById("intel").textContent=(d.intel_ready?d.intel_levels.map((n,i)=>"L"+i+" : "+n).join(" | "):"INTEL LOADING")+" | GPS : "+(d.gps_fix?"FIX":"NO FIX")+" | SAT : "+d.gps_satellites+" | RUNS : "+d.lifetime_runs;
if(firstDeckLoad){document.getElementById('deck').value=d.deck_name||'CASE';document.getElementById('operator').value=d.operator_name||'OPERATOR';firstDeckLoad=false;}
document.getElementById('stats').innerHTML=Object.entries(titles).map(([k,v])=>`<article><label>${v}</label><strong>${d[k]===null?'--':(Number(d[k])||0)}</strong></article>`).join('');
document.getElementById('status').textContent=`RADIO : ${d.mode} | LOG : ${d.storage_enabled?'ON':'OFF'} | SD : ${d.storage_ok?'OK':'--'} | PCAP : ${d.pcap_blocked?'BLOCKED':'NORMAL'} | Updated : ${new Date().toLocaleTimeString()}`;
}catch(e){document.getElementById('status').textContent='Dashboard disconnected: '+e.message}}
refresh();refreshAPs();setInterval(()=>{refresh();refreshAPs()},3000);</script></body></html>)HTML";
  noCache(); server.send_P(200,"text/html",PAGE);
}
}
namespace FGWeb {
bool start() {
  if (started) return true;
  if(FGWardrive::status().logging){Serial.println("[WEB] Stop GRID run before COMMAND LINK");return false;}
  snprintf(AP_PASSWORD,sizeof(AP_PASSWORD),"%08lx%08lx",(unsigned long)esp_random(),(unsigned long)esp_random());
  FGCore::setHopPaused(true);
  esp_wifi_set_promiscuous(false);
  if (!WiFi.mode(WIFI_AP_STA) || !WiFi.softAP(AP_NAME, AP_PASSWORD, 1, false, 2)) {
    WiFi.softAPdisconnect(true); WiFi.mode(WIFI_STA);
    esp_wifi_set_promiscuous(true);
    FGCore::setHopPaused(false);
    Serial.println("[WEB] start FAILED"); return false;
  }
  if (!routesReady) {
    server.on("/", HTTP_GET, sendPage);
    server.on("/json", HTTP_GET, sendJson);
    server.on("/aps", HTTP_GET, sendAPs);
    server.on("/database", HTTP_GET, sendDatabase);
    server.on("/files", HTTP_GET, [](){if(!authorized())return;FGFiles::refresh();sendFiles();});
    server.on("/upload/config", HTTP_POST, [](){
      if(!authorized())return;
      const bool ok=FGUpload::configure(server.arg("ssid"),server.arg("password"),server.arg("key"));
      noCache();server.send(ok?200:400,"text/plain",ok?"SAVED":"INVALID SETTINGS");
    });
    server.on("/upload/send", HTTP_POST, [](){
      if(!authorized())return;
      const String filename=server.arg("filename");
      const bool ok=FGUpload::upload(filename.c_str());
      noCache();server.send(ok?200:409,"text/plain",FGUpload::lastResult());
    });
    server.on("/deck", HTTP_POST, [](){
      if(!authorized())return;
      if(!server.hasArg("name") || !FGDeck::setName(server.arg("name").c_str())) {
        noCache();server.send(400,"text/plain","Invalid deck name (1..16 uppercase A-Z/0-9/-_.@)"); return;
      }
      noCache();server.send(200,"text/plain","SAVED");
    });
    server.on("/clock", HTTP_POST, [](){
      if(!authorized())return;
      const int h=server.arg("h").toInt();
      const int m=server.arg("m").toInt();
      const int sec=server.arg("s").toInt();
      if (!server.hasArg("h")||!server.hasArg("m")||!server.hasArg("s") ||
          h<0 || h>23 || m<0 || m>59 || sec<0 || sec>59 ||
          !FGClock::set((uint8_t)h,(uint8_t)m,(uint8_t)sec)) {
        noCache();server.send(400,"text/plain","Invalid clock");return;
      }
      noCache();server.send(200,"text/plain","CLOCK SET");
    });
    server.on("/operator", HTTP_POST, [](){
      if(!authorized())return;
      if(!server.hasArg("name") || !FGDeck::setOperatorName(server.arg("name").c_str())) {
        noCache();server.send(400,"text/plain","Invalid operator (1..16 uppercase A-Z/0-9/-_.@)");return;
      }
      noCache();server.send(200,"text/plain","SAVED");
    });
    server.onNotFound([](){noCache();server.send(404,"text/plain","Not found");});
    routesReady=true;
  }
  esp_wifi_set_promiscuous(false);
  server.begin(); started=true;
  Serial.printf("[WEB] WiFi and case login password: %s\n",AP_PASSWORD);
  Serial.printf("[WEB] AP ON ssid=%s ip=%s channel=1 (hopping paused)\n", AP_NAME,WiFi.softAPIP().toString().c_str());
  return true;
}
void stop(){
  if(!started)return;
  server.stop();WiFi.softAPdisconnect(true);WiFi.mode(WIFI_STA);
  started=false;esp_wifi_set_promiscuous(true);FGCore::setHopPaused(false);
  Serial.println("[WEB] AP OFF; channel hopping resumed");
}
void tick(){if(started)server.handleClient();}
bool active(){return started;}
const char* address(){return "192.168.4.1";}
const char* ssid(){return AP_NAME;}
}
