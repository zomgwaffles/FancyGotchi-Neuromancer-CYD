#include "fg_ghost_view.h"
#include <assert.h>
using namespace FGGhostView;
int main(){uint8_t b[52]={};Record r;b[0]=1;b[5]=0xaa;b[6]=1;b[7]=(uint8_t)-65;b[8]=3;b[9]=0x4c;b[11]='A';b[12]=1;
 const uint8_t uuid[16]={0,0,0x18,0x0f,0,0,0x10,0,0x80,0,0,0x80,0x5f,0x9b,0x34,0xfb};memcpy(b+36,uuid,16);
 assert(decode(b,r));assert(r.rssi==-65&&r.company==0x4c&&r.type==1&&!strcmp(r.name,"A?"));char addr[18];addressText(r,addr);assert(!strcmp(addr,"AA:00:00:00:00:01"));uint16_t id=0;assert(standardService(r,id)&&id==0x180f);char text[37];uuidText(r,text);assert(!strcmp(text,"0000180F-0000-1000-8000-00805F9B34FB"));assert(!strcmp(serviceLabel(id),"BATTERY SERVICE"));b[35]=1;assert(!decode(b,r));b[35]=0;b[6]=4;assert(!decode(b,r));b[6]=0;b[8]=4;assert(!decode(b,r));b[8]=0;b[7]=1;assert(!decode(b,r));b[7]=128;assert(!decode(b,r));b[7]=(uint8_t)-65;b[0]=b[5]=0;assert(!decode(b,r));puts("GHOST VIEW decoder: PASS");}
