#include "../include/grid_scheduler.h"
#include <cassert>
#include <cstdio>
using namespace GridScheduler;
static Worker w(uint64_t id,uint8_t caps=All,Role current=Standby){Worker x;x.id=id;x.capabilities=caps;x.current=current;return x;}
static bool counts(const Plan& p,unsigned a,unsigned b,unsigned c){return p.valid&&p.counts[0]==a&&p.counts[1]==b&&p.counts[2]==c;}
// Three-worker Wi-Fi profiles: surplus collector goes to 5 GHz (CYD covers 2.4 GHz locally).
static bool wifiSplit(const Plan& p){return counts(p,1,2,0);}
static unsigned retained(const Plan& p,const Worker* x,unsigned n){unsigned r=0;for(unsigned i=0;i<n;++i)r+=p.roles[i]==x[i].current;return r;}
int main(){
 Worker nodes[6]={w(1),w(2),w(3),w(4),w(5),w(6)};
 auto p=allocate(nodes,3,demand(GridRun));assert(p.valid&&!p.unmetMask&&p.counts[0]==1&&p.counts[1]==1&&p.counts[2]==1);
 p=allocate(nodes,6,demand(GhostSignal));assert(p.valid&&!p.unmetMask&&p.counts[2]==6);
 for(unsigned i=0;i<6;++i)nodes[i].current=p.roles[i];
 p=allocate(nodes,6,demand(RFIntel));assert(p.valid&&!p.unmetMask&&p.counts[0]==3&&p.counts[1]==3&&!p.counts[2]);
 p=allocate(nodes,6,demand(GridRun,false));assert(p.valid&&p.counts[0]==3&&p.counts[1]==3&&!p.counts[2]);
 Worker limited[]={w(1,roleBit(Wifi2G)),w(2,roleBit(Wifi5G)),w(3,All)};
 p=allocate(limited,3,demand(GridRun));assert(p.roles[0]==Wifi2G&&p.roles[1]==Wifi5G&&p.roles[2]==Ble);
 p=allocate(limited,2,demand(GridRun));assert(p.valid&&p.unmetMask==roleBit(Ble));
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
 // Actual inventory: three identical collectors. Every profile, fresh start.
 Worker three[]={w(11),w(12),w(13)};
 p=allocate(three,3,demand(Idle));assert(counts(p,1,1,1)&&!p.unmetMask);
 p=allocate(three,3,demand(GridRun));assert(counts(p,1,1,1)&&!p.unmetMask);
 p=allocate(three,3,demand(GridRun,false));assert(wifiSplit(p)&&!p.unmetMask);
 p=allocate(three,3,demand(RFIntel));assert(wifiSplit(p)&&!p.unmetMask);
 p=allocate(three,3,demand(NetIntel));assert(wifiSplit(p)&&!p.unmetMask);
 p=allocate(three,3,demand(GhostSignal));assert(counts(p,0,0,3)&&!p.unmetMask);
 // Transitions from a running 1/1/1 baseline move only the worker that must move.
 Worker run[]={w(11,All,Wifi2G),w(12,All,Wifi5G),w(13,All,Ble)};
 p=allocate(run,3,demand(RFIntel));
 assert(wifiSplit(p)&&p.roles[0]==Wifi2G&&p.roles[1]==Wifi5G&&p.roles[2]==Wifi5G);
 p=allocate(run,3,demand(GridRun,false));assert(wifiSplit(p)&&p.roles[0]==Wifi2G&&p.roles[1]==Wifi5G);
 p=allocate(run,3,demand(GhostSignal));assert(counts(p,0,0,3)&&p.roles[2]==Ble);
 for(unsigned i=0;i<3;++i)run[i].current=p.roles[i];
 p=allocate(run,3,demand(GridRun));assert(counts(p,1,1,1)&&retained(p,run,3)==1);
 // Loss and rejoin: survivors keep their jobs; the deficit is explicit.
 Worker lost[]={w(11,All,Wifi2G),w(12,All,Wifi5G)};
 p=allocate(lost,2,demand(GridRun));assert(p.valid&&p.unmetMask==roleBit(Ble)&&retained(p,lost,2)==2);
 Worker rejoin[]={w(11,All,Wifi2G),w(12,All,Wifi5G),w(13)};
 p=allocate(rejoin,3,demand(GridRun));assert(counts(p,1,1,1)&&!p.unmetMask&&p.roles[2]==Ble&&retained(p,rejoin,3)==2);
 // GRID RUN policy: Wi-Fi coverage outranks BLE when collectors are short.
 Worker lostWifi[]={w(11,All,Wifi2G),w(13,All,Ble)};
 p=allocate(lostWifi,2,demand(GridRun));
 assert(counts(p,1,1,0)&&p.unmetMask==roleBit(Ble)&&p.roles[0]==Wifi2G&&p.roles[1]==Wifi5G);
 Worker bleOnlySurvivor[]={w(11,All,Wifi2G),w(13,roleBit(Ble),Ble)};
 p=allocate(bleOnlySurvivor,2,demand(GridRun));
 assert(counts(p,1,0,1)&&p.unmetMask==roleBit(Wifi5G)&&retained(p,bleOnlySurvivor,2)==2);
 Worker lastOne[]={w(13,All,Ble)};
 p=allocate(lastOne,1,demand(GridRun));assert(p.valid&&p.roles[0]!=Ble&&p.roles[0]!=Standby&&p.counts[2]==0);
 Worker rejoinBle[]={w(11,All,Wifi2G),w(13,All,Wifi5G),w(12)};
 p=allocate(rejoinBle,3,demand(GridRun));assert(counts(p,1,1,1)&&retained(p,rejoinBle,3)==2&&p.roles[2]==Ble);
 // IDLE stays balanced: no Wi-Fi preference, survivors keep their jobs.
 p=allocate(lostWifi,2,demand(Idle));assert(retained(p,lostWifi,2)==2&&p.unmetMask==roleBit(Wifi5G));
 Demand bad=demand(GridRun);bad.primary=8;assert(!allocate(three,3,bad).valid);
 // Repeated planning on an unchanged worker set is a fixed point (no churn).
 Worker settled[]={w(11,All,Wifi2G),w(12,All,Wifi5G),w(13,All,Wifi5G)};
 p=allocate(settled,3,demand(RFIntel));assert(retained(p,settled,3)==3);
 // A legacy 2/1/0 layout converges to 1/2/0 with a single move, then holds.
 Worker legacy[]={w(11,All,Wifi2G),w(12,All,Wifi5G),w(13,All,Wifi2G)};
 p=allocate(legacy,3,demand(RFIntel));assert(counts(p,1,2,0)&&retained(p,legacy,3)==2);
 for(unsigned i=0;i<3;++i)legacy[i].current=p.roles[i];
 p=allocate(legacy,3,demand(RFIntel));assert(retained(p,legacy,3)==3);
 // Six-worker capacity check: larger Wi-Fi surplus still splits evenly.
 p=allocate(nodes,6,demand(NetIntel));assert(counts(p,3,3,0));
 puts("grid_scheduler: PASS");
}
