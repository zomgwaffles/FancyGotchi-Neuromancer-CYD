// Read-only local status dashboard, explicit opt-in. No injection or internet.
#include "fg_web.h"
#include "fg_core.h"
#include "fg_rfintel.h"
#include "fg_storage.h"
#include "fg_deck.h"
#include "fg_clock.h"
#include "fg_apdb.h"
#include "fg_files.h"
#include "fg_upload.h"
#include "fg_gps.h"
#include "fg_wardrive.h"
#include "fg_behavior.h"
#include "fg_plugins.h"
#include "fg_touch.h"
#include <SD.h>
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
  const auto live=FGRFIntel::status();
  const FGStorageStats d = FGStorage::snapshot();
  char response[540];
  snprintf(response, sizeof(response),
    "{\"version\":\"0.18\",\"mode\":\"command-link\",\"channel\":%u,"
    "\"ap_active\":%u,\"ap_unique\":%u,\"stations_active\":%u,"
    "\"stations_unique\":%u,\"frames\":%lu,\"beacons\":%lu,"
    "\"data_frames\":%lu,\"eapol_observed\":%lu,\"queue_drops\":%lu,"
    "\"storage_enabled\":%s,\"storage_ok\":%s,\"pcap_saved\":%lu} ",
    (unsigned)s.channel,(unsigned)live.wifi,(unsigned)s.uniqueAPs,
    (unsigned)s.activeStations,(unsigned)s.uniqueStations,
    (unsigned long)s.frames,(unsigned long)s.beacons,(unsigned long)s.dataFrames,
    (unsigned long)s.eapolObserved,(unsigned long)s.dropped,
    d.enabled?"true":"false",d.present?"true":"false",(unsigned long)d.saved);
  String out=response;
  out.trim();
  if (out.endsWith("}")) out.remove(out.length()-1);
  out+=F(",\"rf_partial\":");out+=(live.partial?"true":"false");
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
  out+=F(",\"gps_logging\":");out+=(run.gpsLoggingAllowed?"true":"false");
  out+=F(",\"hop_ms\":");out+=String(FGPlugins::hopMs());
  out+=F(",\"channel_mask\":");out+=String(FGPlugins::channelsMask());
  out+=F(",\"brightness\":");out+=String(FGPlugins::brightnessPercent());
  out+=F(",\"run_elapsed_s\":");out+=String(run.elapsedMs/1000);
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
  const size_t count = FGRFIntel::copyAccessPoints(aps, LIMIT);
  // Shared strongest live APs; not the full inventory.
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
bool completedCsv(const String& n){
  if(n.length()!=13 || !n.startsWith("NEURO") || !n.endsWith(".CSV"))return false;
  for(unsigned i=5;i<9;++i)if(n[i]<'0'||n[i]>'9')return false;
  return true;
}
void listRuns(){
  if(!authorized())return;
  const long offset=server.arg("offset").toInt();
  if(offset<0 || offset>9999){server.send(400,"text/plain","Invalid offset");return;}
  FGTouch::beginStorageBus();
  if(!SD.begin(5,FGTouch::storageSPI(),4000000)){FGTouch::endStorageBus();server.send(503,"text/plain","SD unavailable");return;}
  File root=SD.open("/");
  if(!root || !root.isDirectory()){if(root)root.close();SD.end();FGTouch::endStorageBus();server.send(503,"text/plain","Directory unavailable");return;}
  String out;out.reserve(1800);out+=F("{\"files\":[");
  uint32_t total=0,shown=0;
  for(File f=root.openNextFile();f;f=root.openNextFile()){
    const char* n=f.name();const char* slash=strrchr(n,'/');if(slash)n=slash+1;
    if(!f.isDirectory() && completedCsv(String(n))){
      if(total>=(uint32_t)offset && shown<24){
        if(shown++)out+=',';
        out+=F("{\"name\":");appendEscapedJson(out,n);out+=F(",\"bytes\":");out+=String((unsigned long)f.size());out+='}';
      }++total;
    }f.close();
  }
  root.close();SD.end();FGTouch::endStorageBus();out+=F("],\"total\":");out+=String(total);out+='}';noCache();server.send(200,"application/json",out);
}
void downloadCsv(){
  if(!authorized())return;
  const String name=server.arg("name");
  if(!completedCsv(name)||FGWardrive::status().logging){server.send(400,"text/plain","Completed numbered CSV only");return;}
  FGTouch::beginStorageBus();
  if(!SD.begin(5,FGTouch::storageSPI(),4000000)){FGTouch::endStorageBus();server.send(503,"text/plain","SD unavailable");return;}
  File f=SD.open(("/"+name).c_str(),FILE_READ);
  if(f && !f.isDirectory()){
    noCache();server.sendHeader("Content-Disposition","attachment; filename="+name);
    server.streamFile(f,"text/csv");
  }else server.send(404,"text/plain","File not found");
  if(f)f.close();SD.end();FGTouch::endStorageBus();
}
void sendSpectrum(){
  if(!authorized())return;
  const auto rf=FGCore::rfView();String out;out.reserve(1600);
  out+=F("{\"frozen\":");out+=(rf.paused?"true":"false");out+=F(",\"window_ms\":");out+=String(rf.elapsedMs);
  out+=F(",\"alerts\":");out+=String(rf.alerts);out+=F(",\"channels\":[");
  for(unsigned i=0;i<11;++i){if(i)out+=',';const auto& c=rf.channel[i];
    char b[160];snprintf(b,sizeof(b),"{\"ch\":%u,\"frames\":%lu,\"dwell\":%lu,\"beacons\":%lu,\"probes\":%lu,\"disconnects\":%lu,\"rssi\":%ld}",i+1,(unsigned long)c.frames,(unsigned long)c.dwellMs,(unsigned long)c.beacons,(unsigned long)c.probes,(unsigned long)c.disconnects,(long)(c.frames?c.rssiSum/(int32_t)c.frames:0));out+=b;
  }out+=F("]}");noCache();server.send(200,"application/json",out);
}
void sendPage() {
  if(!authorized())return;
  static const char PAGE[] PROGMEM = R"HTML(<!doctype html><html lang="en"><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>GRID RUNNER // COMMAND LINK II</title><style>
*{box-sizing:border-box}body{margin:0;background:#05090f;color:#b8e6ef;font:14px monospace}main{max-width:1050px;margin:auto;padding:16px}h1,h2{color:#25f2ef}h1{font-size:21px;border-bottom:1px solid #d83ca0;padding-bottom:16px}h2{font-size:16px}nav{display:flex;flex-wrap:wrap;gap:6px;margin-bottom:20px}button,input,select{font:inherit;background:#091921;color:#c8f7ff;border:1px solid #24777f;padding:8px;margin:4px 0;max-width:100%}button{cursor:pointer}button.active{background:#16464c;border-color:#23f2ef}button:disabled{opacity:.5}section[hidden]{display:none}.grid{display:grid;grid-template-columns:repeat(auto-fit,minmax(145px,1fr));gap:10px}article{border:1px solid #24606a;padding:12px}strong{display:block;color:#25f2ef;font-size:22px;margin-top:8px}small{color:#9bb4bd}.scroll{overflow:auto}table{border-collapse:collapse;width:100%}th,td{padding:8px;text-align:left;border-bottom:1px solid #23404d;white-space:nowrap}a{color:#25f2ef}.bar{background:#25f2ef;height:9px;min-width:0}.warn{color:#ffad46}label{display:block;margin-top:8px}#channels label{display:inline-block;margin-right:10px}
</style></head><body><main><h1>GRID_RUNNER // COMMAND LINK II <small>V0.18</small></h1><p class="warn">RADIO PAUSED // Last sampled RF data, not live scanning</p><nav id="nav"></nav><p id="status">Connecting...</p>
<section id="overview"><h2>SYSTEM OVERVIEW</h2><div class="grid" id="stats"></div><p id="intel"></p></section>
<section id="database" hidden><h2>AP INTEL DATABASE</h2><input id="query" maxlength="32" placeholder="SSID search"><select id="ch"><option value="">All channels</option></select><select id="level"><option value="">All levels</option></select><button id="search">SEARCH ALL</button><button id="cancel">CANCEL</button><p id="dbstatus"></p><button id="prev">PREV</button><button id="next">NEXT</button><div class="scroll"><table><thead><tr><th>SSID</th><th>CH</th><th>RSSI (first seen)</th><th>LEVEL</th></tr></thead><tbody id="dbrows"></tbody></table></div></section>
<section id="rf" hidden><h2>SPECTRAL INTEL // ICE WATCH</h2><p id="rfstatus"></p><div class="scroll"><table><thead><tr><th>CH</th><th>Observed frames / dwell s</th><th>Beacons</th><th>Probes</th><th>Disconnects</th><th>Mean RSSI</th></tr></thead><tbody id="rfrows"></tbody></table></div><small>Sampled Wi-Fi traffic only; not spectrum power or proof of an attack. Unvisited channels are unknown.</small></section>
<section id="runs" hidden><h2>GRID RUN FILES</h2><p id="runstats"></p><button id="refreshFiles">REFRESH</button><button id="filesPrev">PREV</button><button id="filesNext">NEXT</button><div class="scroll"><table><thead><tr><th>Session file</th><th>Bytes</th><th>Export</th></tr></thead><tbody id="files"></tbody></table></div><p id="fileStatus"></p><h2>WDGWARS // MANUAL UPLOAD</h2><input id="wifiSsid" maxlength="32" placeholder="Wi-Fi SSID"><input id="wifiPass" maxlength="63" type="password" placeholder="Wi-Fi password"><input id="wdgKey" maxlength="64" type="password" placeholder="API key"><button id="saveUpload">SAVE SETTINGS</button><select id="uploadFile"></select><button id="sendUpload">UPLOAD CSV</button><p id="uploadStatus"></p></section>
<section id="system" hidden><h2>RADIO CONFIGURATION</h2><div id="channels"></div><label>Hop interval <select id="hop"></select></label><label>Brightness <select id="bright"></select></label><button id="saveRadio">SAVE RADIO</button><p id="radioStatus"></p><h2>DECK IDENTITY</h2><label>Deck <input id="deck" maxlength="16"></label><button id="saveDeck">SAVE DECK</button><label>Operator <input id="operator" maxlength="16"></label><button id="saveOperator">SAVE OPERATOR</button><button id="clock">SYNC CLOCK</button><p id="systemStatus"></p></section>
</main><script>
const $=id=>document.getElementById(id);
const tabs={overview:'OVERVIEW',database:'AP INTEL',rf:'RF TOOLS',runs:'RUNS / FILES',system:'SYSTEM'};
async function get(url){const r=await fetch(url,{cache:'no-store'});if(!r.ok)throw Error(r.status);return r.json()}
async function post(url,data,status){try{const r=await fetch(url,{method:'POST',body:new URLSearchParams(data)});$(status).textContent=await r.text();if(!r.ok)throw Error(r.status)}catch(e){$(status).textContent+=' ERROR '+e.message}}
function row(parent,values){const tr=document.createElement('tr');for(const v of values){const td=document.createElement('td');td.textContent=v;tr.append(td)}parent.append(tr);return tr}
function option(el,value,label){const o=document.createElement('option');o.value=value;o.textContent=label;el.append(o)}
for(const [id,label] of Object.entries(tabs)){const b=document.createElement('button');b.textContent=label;b.classList.toggle('active',id==='overview');b.onclick=()=>{for(const k of Object.keys(tabs))$(k).hidden=k!==id;for(const n of $('nav').children)n.classList.toggle('active',n===b);if(id==='rf')spectrum();if(id==='runs')files()};$('nav').append(b)}
for(let i=1;i<=11;i++){option($('ch'),i,'CH '+i);const l=document.createElement('label'),c=document.createElement('input');c.type='checkbox';c.id='c'+i;l.append(c,' '+i);$('channels').append(l)}
for(let i=0;i<5;i++)option($('level'),i,'L'+i);
for(const h of [750,500,250,150,100])option($('hop'),h,h+' ms');
for(const b of [100,68,35])option($('bright'),b,b+'%');
let first=true;
async function refresh(){try{const d=await get('/json');$('status').textContent='LINK ONLINE | GPS '+(d.gps_fix?'LOCKED':'NO FIX')+' | LOGGING '+(d.gps_logging?'ON':'HOLD')+' | '+d.clock;
const vals={'SAVED AP':d.ap_sd_unique,'SATELLITES':d.gps_satellites,'TOTAL FRAMES':d.frames,'SD FREE MB':d.sd_free_mb,'QUEUE DROPS':d.queue_drops,'LIFETIME RUNS':d.lifetime_runs,'CHIP TEMP':d.chip_temp_c,'LAST RUN SEC':d.run_elapsed_s};
$('stats').replaceChildren();for(const [k,v] of Object.entries(vals)){const a=document.createElement('article'),t=document.createElement('strong');t.textContent=v??'--';a.append(k,t);$('stats').append(a)}
$('intel').textContent=d.intel_ready?d.intel_levels.map((v,i)=>'L'+i+': '+v).join(' | '):'INTEL LOADING';
$('runstats').textContent='Lifetime runs: '+d.lifetime_runs+' | Last run duration: '+d.run_elapsed_s+' s';
if(first){first=false;$('deck').value=d.deck_name;$('operator').value=d.operator_name;$('hop').value=d.hop_ms;$('bright').value=d.brightness;for(let i=1;i<=11;i++)$('c'+i).checked=!!(d.channel_mask&(1<<(i-1)))}
}catch(e){$('status').textContent='LINK ERROR '+e.message}}
let cursor=0,results=[],busy=false,stop=false,filtered=false,total=0,page=0;
function paint(){ $('dbrows').replaceChildren();for(const a of results.slice(page*20,page*20+20))row($('dbrows'),[a.ssid||'(hidden)',a.channel,a.rssi,'L'+a.level]);$('prev').disabled=busy||(!filtered?cursor===0:page===0);$('next').disabled=busy||(!filtered?cursor+20>=total:(page+1)*20>=results.length)}
async function browse(){busy=true;paint();try{const d=await get('/database?offset='+cursor);results=d.aps;total=d.total;page=0;$('dbstatus').textContent='Records '+cursor+'–'+(cursor+results.length)+' / '+total}catch(e){$('dbstatus').textContent='DB ERROR '+e.message}finally{busy=false;paint()}}
$('prev').onclick=()=>{if(filtered){page--;paint()}else{cursor=Math.max(0,cursor-20);browse()}};
$('next').onclick=()=>{if(filtered){page++;paint()}else{cursor+=20;browse()}};
$('cancel').onclick=()=>stop=true;
$('search').onclick=async()=>{if(busy)return;const q=$('query').value.toLowerCase(),ch=$('ch').value,l=$('level').value;cursor=0;page=0;results=[];filtered=!!(q||ch||l);if(!filtered){browse();return}busy=true;stop=false;paint();try{let offset=0;do{const d=await get('/database?offset='+offset);total=d.total;for(const a of d.aps)if((!q||a.ssid.toLowerCase().includes(q))&&(!ch||a.channel==ch)&&(!l||a.level==l))results.push(a);offset+=d.aps.length;$('dbstatus').textContent='Scanned '+offset+' / '+total+' | Matches '+results.length;if(!d.aps.length)break}while(offset<total&&!stop);$('dbstatus').textContent+=(stop?' | CANCELLED':' | COMPLETE')}catch(e){$('dbstatus').textContent+=' | ERROR '+e.message}finally{busy=false;paint()}};
async function spectrum(){try{const d=await get('/spectrum');$('rfstatus').textContent=d.window_ms?'Last '+d.window_ms/1000+' s sample | ICE WATCH alerts '+d.alerts:'No completed RF sample yet';$('rfrows').replaceChildren();for(const c of d.channels){const rate=c.dwell?Math.round(c.frames*1000/c.dwell):null;row($('rfrows'),[c.ch,rate??'--',c.beacons,c.probes,c.disconnects,c.frames?c.rssi+' dBm':'--'])}}catch(e){$('rfstatus').textContent='RF ERROR '+e.message}}
let fileOffset=0;
async function files(){try{const d=await get('/runs?offset='+fileOffset);$('files').replaceChildren();$('uploadFile').replaceChildren();for(const f of d.files){if(!/^NEURO[0-9]{4}[.]CSV$/.test(f.name))continue;const tr=row($('files'),[f.name,f.bytes]);const td=document.createElement('td'),a=document.createElement('a');a.href='/download?name='+encodeURIComponent(f.name);a.textContent='DOWNLOAD';td.append(a);tr.append(td);option($('uploadFile'),f.name,f.name)}$('fileStatus').textContent='Files '+fileOffset+'–'+(fileOffset+d.files.length)+' / '+d.total;$('filesPrev').disabled=fileOffset===0;$('filesNext').disabled=fileOffset+24>=d.total}catch(e){$('fileStatus').textContent='SD ERROR '+e.message}}
$('refreshFiles').onclick=()=>{fileOffset=0;files()};$('filesPrev').onclick=()=>{fileOffset=Math.max(0,fileOffset-24);files()};$('filesNext').onclick=()=>{fileOffset+=24;files()};$('saveRadio').onclick=()=>{let mask=0;for(let i=1;i<=11;i++)if($('c'+i).checked)mask|=1<<(i-1);post('/radio',{mask,hop:$('hop').value,brightness:$('bright').value},'radioStatus')};
$('saveDeck').onclick=()=>post('/deck',{name:$('deck').value},'systemStatus');$('saveOperator').onclick=()=>post('/operator',{name:$('operator').value},'systemStatus');$('clock').onclick=()=>{const n=new Date();post('/clock',{h:n.getHours(),m:n.getMinutes(),s:n.getSeconds()},'systemStatus')};
$('saveUpload').onclick=()=>post('/upload/config',{ssid:$('wifiSsid').value,password:$('wifiPass').value,key:$('wdgKey').value},'uploadStatus');$('sendUpload').onclick=()=>{if($('uploadFile').value&&confirm('Upload selected CSV to WDGWars?'))post('/upload/send',{filename:$('uploadFile').value},'uploadStatus')};
refresh();browse();setInterval(()=>{if(!busy)refresh()},4000);
</script></body></html>)HTML";
  noCache(); server.send_P(200,"text/html",PAGE);
}
}
namespace FGWeb {
bool start() {
  if (started) return true;
  if(FGWardrive::status().logging){FGWardrive::notifyWebBlocked();Serial.println("[WEB] Stop GRID run before COMMAND LINK");return false;}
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
    server.on("/spectrum",HTTP_GET,sendSpectrum);
    server.on("/download",HTTP_GET,downloadCsv);
    server.on("/runs",HTTP_GET,listRuns);
    server.on("/radio",HTTP_POST,[](){
      if(!authorized())return;
      const long mask=server.arg("mask").toInt(),hop=server.arg("hop").toInt(),bright=server.arg("brightness").toInt();
      const bool ok=mask>0 && mask<=2047 && hop>0 && hop<=750 && bright>0 && bright<=100 && FGPlugins::configureRadio(mask,hop,bright);
      noCache();server.send(ok?200:400,"text/plain",ok?"SAVED":"INVALID CONFIGURATION");
    });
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
