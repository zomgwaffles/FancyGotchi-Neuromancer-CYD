#include "fg_upload.h"
#include "fg_touch.h"
#include "fg_wardrive.h"
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <SD.h>
#include <esp_wifi.h>

namespace {
String network,pass,key,result="NOT STARTED";
bool busy=false;
String uploadedSignature;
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
  String sig=signature(filename,length);
  if(length<100 || length>8*1024*1024){result="INVALID CSV SIZE";f.close();SD.end();FGTouch::endStorageBus();break;}
  if(sig==uploadedSignature){result="ALREADY UPLOADED";f.close();SD.end();FGTouch::endStorageBus();break;}
  char header[14]={};f.readBytes(header,13);f.seek(0);
  if(strncmp(header,"WigleWifi-1.6",13)!=0){result="NOT WIGLE 1.6";f.close();SD.end();FGTouch::endStorageBus();break;}
  // Explicit operator action only. Keep AP available for dashboard configuration.
  WiFi.mode(WIFI_AP_STA);
  WiFi.begin(network.c_str(),pass.c_str());
  uint32_t start=millis();
  while(WiFi.status()!=WL_CONNECTED && millis()-start<15000UL)delay(100);
  if(WiFi.status()!=WL_CONNECTED){result="WIFI CONNECT FAILED";f.close();SD.end();FGTouch::endStorageBus();break;}
  WiFiClientSecure client;
  client.setCACert(nullptr); // Replaced below with system trust strategy before enabling uploads.
  result="TLS TRUST NOT CONFIGURED";
  f.close();SD.end();FGTouch::endStorageBus();
 }while(false);
 busy=false;return success;
}
}
