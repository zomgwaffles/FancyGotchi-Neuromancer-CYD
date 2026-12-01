#include "fg_ghost_history.h"
#include <cassert>
#include <cstdio>
using namespace FGGhostHistory;
int main(){
 History h;Record a{},b{};a.address[0]=1;a.rssi=-70;b=a;b.rssi=-50;
 assert(h.enroll(a.address,0));assert(h.enroll(a.address,0));
 Record dup[]={a,b};assert(h.ingest(1,1,dup,2,false,100));assert(h.at(0).surveys==1&&h.at(0).peak==-50);
 assert(!h.ingest(1,1,&a,1,false,101));assert(h.at(0).surveys==1);
 assert(h.ingest(1,2,nullptr,0,true,200));assert(h.at(0).present&&h.at(0).misses==0);
 assert(h.ingest(1,3,nullptr,0,false,300));assert(h.at(0).present);
 assert(h.ingest(1,4,nullptr,0,false,400));assert(!h.at(0).present);
 assert(h.ingest(1,5,&a,1,false,500));assert(h.at(0).reappeared&&h.at(0).returns==1&&h.at(0).surveys==2);
 assert(h.ingest(1,6,&a,1,false,600));assert(!h.at(0).reappeared&&h.at(0).returns==1);
 b.addressType=1;assert(h.ingest(1,7,&b,1,false,700));assert(h.at(0).surveys==3);
 a.rssi=1;assert(!h.ingest(1,8,&a,1,false,800));a.rssi=-70;
 assert(h.ingest(2,1,&a,1,false,900));assert(h.at(0).surveys==1&&h.at(0).returns==0&&h.at(0).firstMs==900);
 h.resetSession();assert(h.at(0).enrolled&&!h.at(0).seen);
 assert(h.ingest(2,1,&a,1,false,1000));assert(h.at(0).surveys==1);
 for(unsigned i=2;i<=16;++i){uint8_t id[6]={(uint8_t)i};assert(h.enroll(id,0));}uint8_t overflow[6]={17};assert(!h.enroll(overflow,0));
 printf("PASS: enrollment, dedup, replay, truncation, absence, reappearance, type isolation, invalid input, owner reset, session reset, capacity; History=%zu bytes\n",sizeof(History));
}
