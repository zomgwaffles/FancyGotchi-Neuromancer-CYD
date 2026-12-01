#include "fg_ghost_enroll.h"
#include <assert.h>
using namespace FGGhostEnroll;
int main(){Key keys[Capacity]{};size_t n=0;Key k{};assert(FGArrayCount::parseOwned("C2:01:02:03:04:05,1",k));assert(eligible(k));assert(change(keys,n,k,true)==2&&n==1);assert(change(keys,n,k,true)==1&&n==1);char b[20];line(k,b);assert(!strcmp(b,"C2:01:02:03:04:05,1"));Key a=k;a.bytes[5]=0x42;assert(!eligible(a)&&change(keys,n,a,true)==0);a.bytes[6]=0;assert(eligible(a));assert(change(keys,n,a,true)==2);assert(change(keys,n,k,false)==2&&n==1&&index(keys,n,a)==0);assert(change(keys,n,k,false)==1);for(unsigned i=1;n<Capacity;++i){a.bytes[0]=i;if(index(keys,n,a)<0)assert(change(keys,n,a,true)==2);}a.bytes[0]=99;assert(change(keys,n,a,true)==0);assert(change(keys,n,keys[0],false)==2);puts("GHOST ENROLL: PASS");}
