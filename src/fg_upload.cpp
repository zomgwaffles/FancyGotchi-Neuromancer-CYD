#include "fg_upload.h"
#include "fg_touch.h"
#include "fg_wardrive.h"
#include "fg_gps.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <SD.h>
#include <esp_wifi.h>
#include <mbedtls/sha256.h>
#include <time.h>

namespace {
String network,pass,key,result="NOT STARTED";
bool busy=false;
String uploadedSignature;
const char ROOT_CA[] = R"PEM(-----BEGIN CERTIFICATE-----
MIIFazCCA1OgAwIBAgIRAIIQz7DSQONZRGPgu2OCiwAwDQYJKoZIhvcNAQELBQAw
TzELMAkGA1UEBhMCVVMxKTAnBgNVBAoTIEludGVybmV0IFNlY3VyaXR5IFJlc2Vh
cmNoIEdyb3VwMRUwEwYDVQQDEwxJU1JHIFJvb3QgWDEwHhcNMTUwNjA0MTEwNDM4
WhcNMzUwNjA0MTEwNDM4WjBPMQswCQYDVQQGEwJVUzEpMCcGA1UEChMgSW50ZXJu
ZXQgU2VjdXJpdHkgUmVzZWFyY2ggR3JvdXAxFTATBgNVBAMTDElTUkcgUm9vdCBY
MTCCAiIwDQYJKoZIhvcNAQEBBQADggIPADCCAgoCggIBAK3oJHP0FDfzm54rVygc
h77ct984kIxuPOZXoHj3dcKi/vVqbvYATyjb3miGbESTtrFj/RQSa78f0uoxmyF+
0TM8ukj13Xnfs7j/EvEhmkvBioZxaUpmZmyPfjxwv60pIgbz5MDmgK7iS4+3mX6U
A5/TR5d8mUgjU+g4rk8Kb4Mu0UlXjIB0ttov0DiNewNwIRt18jA8+o+u3dpjq+sW
T8KOEUt+zwvo/7V3LvSye0rgTBIlDHCNAymg4VMk7BPZ7hm/ELNKjD+Jo2FR3qyH
B5T0Y3HsLuJvW5iB4YlcNHlsdu87kGJ55tukmi8mxdAQ4Q7e2RCOFvu396j3x+UC
B5iPNgiV5+I3lg02dZ77DnKxHZu8A/lJBdiB3QW0KtZB6awBdpUKD9jf1b0SHzUv
KBds0pjBqAlkd25HN7rOrFleaJ1/ctaJxQZBKT5ZPt0m9STJEadao0xAH0ahmbWn
OlFuhjuefXKnEgV4We0+UXgVCwOPjdAvBbI+e0ocS3MFEvzG6uBQE3xDk3SzynTn
jh8BCNAw1FtxNrQHusEwMFxIt4I7mKZ9YIqioymCzLq9gwQbooMDQaHWBfEbwrbw
qHyGO0aoSCqI3Haadr8faqU9GY/rOPNk3sgrDQoo//fb4hVC1CLQJ13hef4Y53CI
rU7m2Ys6xt0nUW7/vGT1M0NPAgMBAAGjQjBAMA4GA1UdDwEB/wQEAwIBBjAPBgNV
HRMBAf8EBTADAQH/MB0GA1UdDgQWBBR5tFnme7bl5AFzgAiIyBpY9umbbjANBgkq
hkiG9w0BAQsFAAOCAgEAVR9YqbyyqFDQDLHYGmkgJykIrGF1XIpu+ILlaS/V9lZL
ubhzEFnTIZd+50xx+7LSYK05qAvqFyFWhfFQDlnrzuBZ6brJFe+GnY+EgPbk6ZGQ
3BebYhtF8GaV0nxvwuo77x/Py9auJ/GpsMiu/X1+mvoiBOv/2X/qkSsisRcOj/KK
NFtY2PwByVS5uCbMiogziUwthDyC3+6WVwW6LLv3xLfHTjuCvjHIInNzktHCgKQ5
ORAzI4JMPJ+GslWYHb4phowim57iaztXOoJwTdwJx4nLCgdNbOhdjsnvzqvHu7Ur
TkXWStAmzOVyyghqpZXjFaH3pO3JLF+l+/+sKAIuvtd7u+Nxe5AW0wdeRlN8NwdC
jNPElpzVmbUq4JUagEiuTDkHzsxHpFKVK7q4+63SM1N95R1NbdWhscdCb+ZAJzVc
oyi3B43njTOQ5yOf+1CceWxG1bQVs5ZufpsMljq4Ui0/1lvh+wjChP4kqKOJ2qxq
4RgqsahDYVvTH9w7jXbyLeiNdd8XM2w9U/t7y0Ff/9yi0GE44Za4rF2LN9d11TPA
mRGunUHBcnWEvgJBQl9nJEiU0Zsnvgc/ubhPgXRR4Xq37Z0j4r7g1SgEEzwxA57d
emyPxgcYxn/eR44/KJ4EBs+lVDR3veyJm+kXQ99b21/+jh5Xos1AnX5iItreGCc=
-----END CERTIFICATE-----)PEM";
String fingerprint(File& f) {
  unsigned char digest[32];
  mbedtls_sha256_context ctx;
  mbedtls_sha256_init(&ctx);mbedtls_sha256_starts_ret(&ctx,0);
  uint8_t buf[512];f.seek(0);
  while(f.available()) {size_t n=f.read(buf,sizeof(buf));if(!n)break;mbedtls_sha256_update_ret(&ctx,buf,n);}
  mbedtls_sha256_finish_ret(&ctx,digest);mbedtls_sha256_free(&ctx);f.seek(0);
  char out[65];for(int i=0;i<32;i++)sprintf(out+i*2,"%02x",digest[i]);out[64]=0;return String(out);
}
bool sendAll(WiFiClientSecure& client,const uint8_t* data,size_t len) {
  size_t done=0;uint32_t last=millis();
  while(done<len) {
    const size_t n=client.write(data+done,len-done);
    if(n){done+=n;last=millis();}
    else if(!client.connected() || millis()-last>10000UL)return false;
    else delay(5);
  }
  return true;
}
bool sendText(WiFiClientSecure& client,const String& s) {
  return sendAll(client,(const uint8_t*)s.c_str(),s.length());
}
String signature(const char* filename,uint32_t size) {
  return String(filename)+":"+String(size);
}
bool validFile(const char* filename) {
  if(!filename || !*filename || strchr(filename,'/') || strchr(filename,'\\'))return false;
  String n(filename);n.toUpperCase();
  return n.startsWith("NEURO") && n.endsWith(".CSV") && n!="NEURO_SIM.CSV";
}
}
namespace FGUpload {
void begin(){
 Preferences p;
 if(p.begin("fg-upload",true)){
   network=p.getString("ssid","");
   pass=p.getString("pass","");
   key=p.getString("key","");
   uploadedSignature=p.getString("last","");
   p.end();
 }
}
bool configure(const String& s,const String& password,const String& apiKey){
 if(s.length()>32 || password.length()>63 || apiKey.length()>256 || busy)return false;
 Preferences p;if(!p.begin("fg-upload",false))return false;
 if(s.length()){network=s;pass=password;p.putString("ssid",network);p.putString("pass",pass);}
 if(apiKey.length()){key=apiKey;p.putString("key",key);}
 p.end();result="CONFIG SAVED";return true;
}
String ssid(){return network;}
bool configured(){return network.length() && key.length();}
bool connected(){return WiFi.status()==WL_CONNECTED;}
String lastResult(){return result;}
bool upload(const char* filename){
 if(busy){result="BUSY";return false;}
 if(!validFile(filename)){result="INVALID CSV";return false;}
 if(FGWardrive::status().logging){result="STOP SCAN FIRST";return false;}
 if(!configured()){result="CONFIGURE WIFI AND KEY";return false;}
 busy=true;
 bool success=false;
 do {
  FGTouch::beginStorageBus();
  if(!SD.begin(5,FGTouch::storageSPI(),4000000)){result="SD MOUNT FAILED";FGTouch::endStorageBus();break;}
  String path=String("/")+filename;
  File f=SD.open(path,FILE_READ);
  if(!f || f.isDirectory()){result="CSV NOT FOUND";if(f)f.close();SD.end();FGTouch::endStorageBus();break;}
  const uint32_t length=f.size();
  String sig=fingerprint(f);
  if(length<100 || length>40UL*1024UL*1024UL){result="INVALID CSV SIZE";f.close();SD.end();FGTouch::endStorageBus();break;}
  if(sig==uploadedSignature){result="ALREADY UPLOADED";f.close();SD.end();FGTouch::endStorageBus();break;}
  char header[14]={};f.readBytes(header,13);f.seek(0);
  if(strncmp(header,"WigleWifi-1.6",13)!=0){result="NOT WIGLE 1.6";f.close();SD.end();FGTouch::endStorageBus();break;}
  // Explicit operator action only. Keep AP available for dashboard configuration.
  WiFi.mode(WIFI_AP_STA);
  WiFi.begin(network.c_str(),pass.c_str());
  uint32_t start=millis();
  while(WiFi.status()!=WL_CONNECTED && millis()-start<15000UL)delay(100);
  if(WiFi.status()!=WL_CONNECTED){result="WIFI CONNECT FAILED";f.close();SD.end();FGTouch::endStorageBus();break;}
  // TLS requires valid UTC to verify certificate validity dates.
  // A GPS fix provides UTC; time is not fabricated from uptime.
  const auto gps=FGGps::snapshot();
  if(!gps.timeValid || !FGGps::hasFreshFix()){result="GPS UTC REQUIRED FOR TLS";f.close();SD.end();FGTouch::endStorageBus();break;}
  struct tm utc={};
  int year,month,day,hour,minute,second;
  if(sscanf(gps.utc,"%d-%d-%d %d:%d:%d",&year,&month,&day,&hour,&minute,&second)!=6){result="INVALID GPS UTC";f.close();SD.end();FGTouch::endStorageBus();break;}
  utc.tm_year=year-1900;utc.tm_mon=month-1;utc.tm_mday=day;utc.tm_hour=hour;utc.tm_min=minute;utc.tm_sec=second;
  setenv("TZ","UTC0",1);tzset();
  struct timeval tv={};tv.tv_sec=mktime(&utc);settimeofday(&tv,nullptr);
  WiFiClientSecure client;client.setCACert(ROOT_CA);client.setTimeout(20000);
  if(!client.connect("wdgwars.pl",443)){result="TLS CONNECT FAILED";f.close();SD.end();FGTouch::endStorageBus();break;}
  const String boundary="----Neuromancer"+String((uint32_t)esp_random(),HEX);
  const String prefix="--"+boundary+"\r\nContent-Disposition: form-data; name=\"file\"; filename=\""+String(filename)+"\"\r\nContent-Type: text/csv\r\n\r\n";
  const String suffix="\r\n--"+boundary+"--\r\n";
  const uint32_t total=prefix.length()+length+suffix.length();
  String request="POST /api/upload-csv HTTP/1.1\r\nHost: wdgwars.pl\r\nX-API-Key: "+key+
    "\r\nContent-Type: multipart/form-data; boundary="+boundary+
    "\r\nContent-Length: "+String(total)+"\r\nConnection: close\r\n\r\n";
  bool sent=sendText(client,request)&&sendText(client,prefix);
  uint8_t buf[1024];uint32_t uploaded=0;
  while(sent && uploaded<length){
    size_t n=f.read(buf,min((size_t)sizeof(buf),(size_t)(length-uploaded)));
    if(!n || !sendAll(client,buf,n)){sent=false;break;}
    uploaded+=n;delay(0);
  }
  if(sent)sent=sendText(client,suffix);
  f.close();SD.end();FGTouch::endStorageBus();
  if(!sent){result="UPLOAD TRANSPORT ERROR";client.stop();break;}
  String statusLine=client.readStringUntil('\n');statusLine.trim();
  int status=0;sscanf(statusLine.c_str(),"HTTP/%*s %d",&status);
  String response;uint32_t last=millis();
  while(client.connected() || client.available()){
    while(client.available()){
      const char ch=(char)client.read();
      if(response.length()<2048)response+=ch;
      last=millis();
    }
    if(millis()-last>20000UL)break;
    delay(10);
  }
  client.stop();
  if(status==200 || status==201 || status==202){
    // Server response must explicitly confirm success; 202 is queued, not completed.
    if(response.indexOf("\"ok\":true")>=0 || response.indexOf("\"ok\": true")>=0){
      Preferences p;if(p.begin("fg-upload",false)){p.putString("last",sig);p.end();}
      uploadedSignature=sig;success=true;result=status==202?"UPLOAD QUEUED":"UPLOAD ACCEPTED";
    } else result="UNCONFIRMED RESPONSE";
  } else result="HTTP "+String(status);
 }while(false);
 busy=false;return success;
}
}
