#include "fg_files.h"
#include "fg_touch.h"
#include "fg_wardrive.h"
#include "fg_web.h"
#include <SD.h>
#include <SPI.h>
#include <cstring>
#include <strings.h>
#include <cstdio>

// Capture/session inventory and explicit CSV removal; SD I/O on main loop only.
namespace {
constexpr uint8_t MAX_FILES=24;
FGFiles::Entry entries[MAX_FILES]{};
FGFiles::Status fileStatus{};
bool wasOpen=false;
uint32_t lastRefresh=0;
constexpr uint32_t REFRESH_MS=30000;
bool eligible(const char* n){
  if(!n)return false;
  const size_t length=strlen(n);
  if(length<5)return false;
  return strcasecmp(n+length-4,".CSV")==0 || strcasecmp(n+length-5,".PCAP")==0;
}
void doRefresh(){
  lastRefresh=millis();
  const uint8_t previous=fileStatus.selected;
  fileStatus.present=false;fileStatus.count=0;fileStatus.more=false;fileStatus.totalBytes=0;fileStatus.cardBytes=0;fileStatus.usedBytes=0;
  FGTouch::beginStorageBus();
  if(!SD.begin(5,FGTouch::storageSPI(),4000000)) {
    FGTouch::endStorageBus(); ++fileStatus.errors;
    Serial.printf("[FILES] SD mount failed err=%lu\n",(unsigned long)fileStatus.errors);
    return;
  }
  File root=SD.open("/");
  if(!root || !root.isDirectory()){
    ++fileStatus.errors;
    if(root) root.close();
    SD.end();
    FGTouch::endStorageBus();
    return;
  }
  File item=root.openNextFile();
  while(item){
    if(!item.isDirectory()) {
      const char* path=item.name();
      const char* slash=strrchr(path,'/');
      const char* filename=slash?slash+1:path;
      if(eligible(filename) && strlen(filename)<sizeof(entries[0].name)){
        if(fileStatus.count<MAX_FILES){
          auto& e=entries[fileStatus.count++];
          snprintf(e.name,sizeof(e.name),"%s",filename);
          e.bytes=(uint32_t)item.size();
          fileStatus.totalBytes+=e.bytes;
        } else fileStatus.more=true;
      }
    }
    item.close();item=root.openNextFile();
  }
  root.close();
  fileStatus.cardBytes=SD.totalBytes();
  fileStatus.usedBytes=SD.usedBytes();
  SD.end();FGTouch::endStorageBus();
  fileStatus.present=true;
  fileStatus.selected=fileStatus.count ? (previous<fileStatus.count?previous:0):0;
  Serial.printf("[FILES] SD OK count=%u%s listedKB=%lu\n",
    (unsigned)fileStatus.count,fileStatus.more?"+":"",(unsigned long)(fileStatus.totalBytes/1024UL));
}
}
namespace FGFiles {
void begin(){fileStatus={};wasOpen=false;lastRefresh=0;}
void tick(bool onFilePage){
  if(onFilePage && (!wasOpen || (uint32_t)(millis()-lastRefresh)>=REFRESH_MS))doRefresh();
  wasOpen=onFilePage;
}
void refresh(){doRefresh();}
bool isCsv(const char* name){
  if(!name)return false;
  const size_t n=strlen(name);
  return n>4 && n<sizeof(entries[0].name) && !strchr(name,'/') &&
    !strchr(name,'\\') && !strchr(name,':') && strcasecmp(name+n-4,".CSV")==0;
}
bool removeCsv(const char* name){
  const auto run=FGWardrive::status();
  if(!isCsv(name)||run.logging||run.simulated||FGWeb::active())return false;
  char path[sizeof(entries[0].name)+1];
  snprintf(path,sizeof(path),"/%s",name);
  FGTouch::beginStorageBus();
  if(!SD.begin(5,FGTouch::storageSPI(),4000000)){
    FGTouch::endStorageBus();++fileStatus.errors;return false;
  }
  File f=SD.open(path,FILE_READ);
  const bool regular=f&&!f.isDirectory();
  if(f)f.close();
  const bool ok=regular&&SD.remove(path)&&!SD.exists(path);
  SD.end();FGTouch::endStorageBus();
  if(!ok)++fileStatus.errors;
  Serial.printf("[FILES] CSV delete %s: %s\n",name,ok?"OK":"FAILED");
  doRefresh();
  return ok;
}
void next(){if(fileStatus.count)fileStatus.selected=(fileStatus.selected+1)%fileStatus.count;}
Status snapshot(){return fileStatus;}
bool selected(Entry& out){return at(fileStatus.selected,out);}
bool at(uint8_t index,Entry& out){if(!fileStatus.present || index>=fileStatus.count)return false;out=entries[index];return true;}
}
