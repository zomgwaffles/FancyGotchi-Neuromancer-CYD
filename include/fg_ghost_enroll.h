#pragma once
#include "fg_array_count.h"
#include <stdio.h>
namespace FGGhostEnroll {
using Key=FGArrayCount::Key;
constexpr size_t Capacity=16;
inline bool eligible(const Key& k){
 bool nz=false;for(unsigned i=0;i<6;++i)nz|=k.bytes[i]!=0;
 // Explicitly authorized devices with stable advertised public or static random IDs.
 return nz&&(k.bytes[6]==0||(k.bytes[6]==1&&(k.bytes[5]&0xc0)==0xc0));
}
inline int index(const Key* list,size_t n,const Key& k){
 for(size_t i=0;i<n;++i)if(!memcmp(list[i].bytes,k.bytes,7))return (int)i;
 return -1;
}
inline void line(const Key& k,char (&b)[20]){
 snprintf(b,sizeof(b),"%02X:%02X:%02X:%02X:%02X:%02X,%c",(unsigned)k.bytes[5],(unsigned)k.bytes[4],(unsigned)k.bytes[3],(unsigned)k.bytes[2],(unsigned)k.bytes[1],(unsigned)k.bytes[0],(char)('0'+k.bytes[6]));
}
// 0 rejected, 1 unchanged, 2 changed. Removal supports legacy enrolled IDs.
inline int change(Key* list,size_t& n,const Key& k,bool add){
 if(n>Capacity)return 0;
 const int i=index(list,n,k);
 if(add){if(i>=0)return 1;if(!eligible(k)||n>=Capacity)return 0;list[n++]=k;return 2;}
 if(i<0)return 1;
 for(size_t j=(size_t)i+1;j<n;++j)list[j-1]=list[j];
 list[--n]=Key{};return 2;
}
}
