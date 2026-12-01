#include "fg_ghost_session.h"
#include <cassert>
#include <cstdio>
using namespace FGGhostSession;
int main(){
 Session h;Key k[2]{};k[0].bytes[0]=1;k[1].bytes[0]=2;k[1].bytes[6]=1; // rotating: excluded
 Snapshot s{};s.valid=true;s.bridge=1;s.session=2;s.owner=3;s.survey=4;s.count=2;
 assert(h.configure(k,2,s)&&h.count()==1&&!h.pending(s));
 uint8_t records[2][52]{};records[0][0]=1;records[0][7]=(uint8_t)-65;records[1][0]=9;records[1][7]=(uint8_t)-40;
 bool ok=true;auto read=[&](uint16_t i,uint8_t (&out)[52]){if(!ok&&i==1)return false;memcpy(out,records[i],52);return true;};auto verify=[](){return true;};
 ++s.survey;assert(h.ingest(s,100,read,verify)==First&&h.eventCount()==1&&h.device(0).surveys==1);
 assert(!h.ingest(s,101,read,verify)&&h.device(0).surveys==1);
 assert(!h.configure(k,2,s)&&h.eventCount()==1);
 s.count=0;s.truncated=true;++s.survey;h.ingest(s,200,read,verify);assert(h.device(0).misses==0&&!strcmp(h.presence(0),"PARTIAL"));
 s.truncated=false;++s.survey;h.ingest(s,300,read,verify);assert(h.device(0).present&&!strcmp(h.presence(0),"MISSED 1"));
 ++s.survey;assert(h.ingest(s,400,read,verify)==Missed&&!h.device(0).present);
 s.count=2;++s.survey;assert(h.ingest(s,500,read,verify)==Returned&&h.device(0).returns==1&&h.eventCount()==3);
 h.unavailable();assert(!strcmp(h.presence(0),"UNKNOWN"));++s.survey;assert(h.ingest(s,600,read,verify)==First&&h.device(0).returns==0);
 ++s.survey;ok=false;assert(!h.ingest(s,700,read,verify)&&!h.fresh()&&h.device(0).surveys==1);ok=true;
 ++s.survey;assert(!h.ingest(s,800,read,[](){return false;})&&!h.fresh());
 ++s.survey;++s.session;assert(h.ingest(s,900,read,verify)==First&&h.eventCount()==1);
 assert(h.configure(nullptr,0,s)&&h.count()==0&&h.eventCount()==0);
 printf("GHOST SESSION: PASS, %zu bytes\n",sizeof(Session));
}
