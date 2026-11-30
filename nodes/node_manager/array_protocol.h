#pragma once
#include <Arduino.h>
#include <NimBLEDevice.h>
#include <mbedtls/md.h>
#include <stddef.h>
#include <cstring>
#if __has_include("dualcore_key.local.h")
#include "dualcore_key.local.h"
#define ARRAY_KEY_READY 1
#else
static const uint8_t FG_DUAL_KEY[32]={};
#define ARRAY_KEY_READY 0
#endif
// Single-node record bench: kinds 1/2/3 telemetry, 4..8 record fragments, 10 record ACK.
static constexpr uint16_t RECORD_CAP=32;
static constexpr uint8_t RECORD_BYTES=40;
inline bool recordKind(uint8_t k){return k>=4&&k<=8;}
struct __attribute__((packed)) ArrayMsg {
 uint16_t company=0xffff;
 uint8_t magic=0xd9,version=1,kind=0,slot=0;
 uint64_t id=0;
 uint16_t seq=0,count=0;
 uint8_t tag[8]={};
};
static_assert(sizeof(ArrayMsg)==26,"legacy BLE advertisement size");
inline bool mac(ArrayMsg& m,bool verify,uint64_t recordNode=0){
 if(!ARRAY_KEY_READY)return false;
 uint8_t digest[32];auto* md=mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
 uint8_t input[offsetof(ArrayMsg,tag)+8];
 size_t len=offsetof(ArrayMsg,tag);
 memcpy(input,&m,len);
 if(recordKind(m.kind)){if(!recordNode)return false;memcpy(input+len,&recordNode,8);len+=8;}
 if(!md||mbedtls_md_hmac(md,FG_DUAL_KEY,sizeof(FG_DUAL_KEY),input,len,digest))return false;
 if(!verify){memcpy(m.tag,digest,8);return true;}
 uint8_t diff=0;for(int i=0;i<8;++i)diff|=m.tag[i]^digest[i];
 return !diff&&m.company==0xffff&&m.magic==0xd9&&m.version==1&&(m.id||recordKind(m.kind));
}
inline bool decode(const NimBLEAdvertisedDevice* d,ArrayMsg& m,uint64_t recordNode=0){
 if(!d->haveManufacturerData())return false;
 auto v=d->getManufacturerData();if(v.size()!=sizeof(m))return false;
 memcpy(&m,v.data(),sizeof(m));return mac(m,true,recordNode);
}
inline bool sendMsg(NimBLEAdvertising* adv,ArrayMsg m,uint64_t recordNode=0){
 if(!mac(m,false,recordNode))return false;
 NimBLEAdvertisementData data;
 if(!data.setFlags(6)||!data.setManufacturerData((const uint8_t*)&m,sizeof(m)))return false;
 adv->stop();return adv->setAdvertisementData(data)&&adv->start();
}
inline const uint8_t* channels(uint8_t slot,size_t& n){
 static const uint8_t a[]={4,5,6,7},b[]={8,9,10,11};
 // Initial conservative non-DFS 5 GHz US bench set; driver/regulatory rules still apply.
 static const uint8_t c[]={36,40,44,48,149,153,157,161,165};
 switch(slot){case 1:n=sizeof(a);return a;case 2:n=sizeof(b);return b;case 3:n=sizeof(c);return c;default:n=0;return nullptr;}
}
inline NimBLEAdvertising* startRadio(const char* name,NimBLEScanCallbacks* cb){
 if(!ARRAY_KEY_READY){Serial.println("[ARRAY] Missing local key");return nullptr;}
 if(!NimBLEDevice::init(name))return nullptr;
 auto* scan=NimBLEDevice::getScan();
 scan->setScanCallbacks(cb,true);scan->setActiveScan(false);scan->setInterval(160);scan->setWindow(64);
 scan->setMaxResults(0);
 auto* adv=NimBLEDevice::getAdvertising();
 adv->setConnectableMode(BLE_GAP_CONN_MODE_NON);
 adv->setMinInterval(160);adv->setMaxInterval(240);
 if(!scan->start(0,false,true))return nullptr;
 return adv;
}
