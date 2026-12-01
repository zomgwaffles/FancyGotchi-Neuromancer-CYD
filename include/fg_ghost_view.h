#pragma once
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
// Decodes the existing 52-byte worker record. No identity inference or persistence.
namespace FGGhostView {
struct Record {uint8_t address[6]={},type=0;int8_t rssi=0;uint8_t flags=0;uint16_t company=0;char name[25]={};uint8_t service[16]={};};
inline bool decode(const uint8_t (&raw)[52],Record& out){
 bool nz=false;for(unsigned i=0;i<6;++i)nz|=raw[i]!=0;
 const int8_t rssi=(int8_t)raw[7];
 if(!nz||raw[6]>3||rssi>0||rssi<-127||(raw[8]&~3u)||raw[35])return false;
 Record r;memcpy(r.address,raw,6);r.type=raw[6];r.rssi=rssi;r.flags=raw[8];r.company=(uint16_t)raw[9]|((uint16_t)raw[10]<<8);
 for(unsigned i=0;i<24&&raw[11+i];++i)r.name[i]=raw[11+i]>=32&&raw[11+i]<=126?(char)raw[11+i]:'?';
 memcpy(r.service,raw+36,16);out=r;return true;
}
inline const char* addressType(uint8_t t){switch(t){case 0:return "PUBLIC";case 1:return "RANDOM";case 2:return "PUBLIC ID";case 3:return "RANDOM ID";default:return "UNKNOWN";}}
inline void addressText(const Record& r,char (&b)[18]){snprintf(b,sizeof(b),"%02X:%02X:%02X:%02X:%02X:%02X",(unsigned)r.address[5],(unsigned)r.address[4],(unsigned)r.address[3],(unsigned)r.address[2],(unsigned)r.address[1],(unsigned)r.address[0]);}
inline bool standardService(const Record& r,uint16_t& value){
 static const uint8_t suffix[12]={0,0,0x10,0,0x80,0,0,0x80,0x5f,0x9b,0x34,0xfb};
 if(!(r.flags&2)||r.service[0]||r.service[1]||memcmp(r.service+4,suffix,12))return false;
 value=((uint16_t)r.service[2]<<8)|r.service[3];return true;
}
inline const char* serviceLabel(uint16_t id){switch(id){case 0x1800:return "GENERIC ACCESS";case 0x1801:return "GENERIC ATTRIBUTE";case 0x1809:return "HEALTH THERMOMETER";case 0x180a:return "DEVICE INFORMATION";case 0x180d:return "HEART RATE";case 0x180f:return "BATTERY SERVICE";case 0x1812:return "HUMAN INTERFACE";case 0x181a:return "ENVIRONMENTAL SENSING";case 0x1826:return "FITNESS MACHINE";default:return "ADVERTISED SERVICE";}}
inline void uuidText(const Record& r,char (&b)[37]){unsigned pos=0;static const char hex[]="0123456789ABCDEF";for(unsigned i=0;i<16;++i){if(i==4||i==6||i==8||i==10)b[pos++]='-';b[pos++]=hex[r.service[i]>>4];b[pos++]=hex[r.service[i]&15];}b[pos]=0;}
}
