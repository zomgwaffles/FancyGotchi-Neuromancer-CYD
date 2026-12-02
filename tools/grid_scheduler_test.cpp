#include "../include/grid_scheduler.h"
#include <cassert>
#include <cstdio>
using namespace GridScheduler;
static Worker w(uint64_t id,uint8_t caps=All,Role current=Standby){Worker x;x.id=id;x.capabilities=caps;x.current=current;return x;}
int main(){
 Worker nodes[6]={w(1),w(2),w(3),w(4),w(5),w(6)};
 auto p=allocate(nodes,3,demand(GridRun));assert(p.valid&&!p.unmetMask&&p.counts[0]==1&&p.counts[1]==1&&p.counts[2]==1);
 p=allocate(nodes,6,demand(GhostSignal));assert(p.valid&&!p.unmetMask&&p.counts[2]==6);
 for(unsigned i=0;i<6;++i)nodes[i].current=p.roles[i];
 p=allocate(nodes,6,demand(RFIntel));assert(p.valid&&!p.unmetMask&&p.counts[0]==3&&p.counts[1]==3&&!p.counts[2]);
 p=allocate(nodes,6,demand(GridRun,false));assert(p.valid&&p.counts[0]==3&&p.counts[1]==3&&!p.counts[2]);
 Worker limited[]={w(1,bit(Wifi2G)),w(2,bit(Wifi5G)),w(3,All)};
 p=allocate(limited,3,demand(GridRun));assert(p.roles[0]==Wifi2G&&p.roles[1]==Wifi5G&&p.roles[2]==Ble);
 p=allocate(limited,2,demand(GridRun));assert(p.valid&&p.unmetMask==bit(Ble));
 p=allocate(limited,3,demand(GhostSignal));assert(p.roles[0]==Standby&&p.roles[1]==Standby&&p.roles[2]==Ble);
 Worker stable[]={w(1,All,Ble),w(2,All,Wifi5G),w(3,All,Wifi2G)};
 p=allocate(stable,3,demand(GridRun));for(unsigned i=0;i<3;++i)assert(p.roles[i]==stable[i].current);
 Worker shuffled[]={w(3),w(1),w(2)};
 auto a=allocate(nodes,3,demand(GhostSignal));auto b=allocate(shuffled,3,demand(GhostSignal));
 assert(a.counts[2]==b.counts[2]);
 Worker ordered[]={w(1),w(2),w(3)};
 a=allocate(ordered,3,demand(GridRun));b=allocate(shuffled,3,demand(GridRun));
 assert(a.roles[0]==b.roles[1]&&a.roles[1]==b.roles[2]&&a.roles[2]==b.roles[0]);
 p=allocate(nullptr,0,demand(GridRun));assert(p.valid&&p.unmetMask==All);
 Worker duplicate[]={w(1),w(1)};assert(!allocate(duplicate,2,demand(GridRun)).valid);
 assert(!allocate(nodes,7,demand(GridRun)).valid);
 Worker invalid[]={w(1,8)};assert(!allocate(invalid,1,demand(GridRun)).valid);
 puts("grid_scheduler: PASS");
}
