#pragma once
#include <stdint.h>
#include <stddef.h>
// P5.2A pure planning model. No radio, protocol, persistence or heap allocation.
// Role numbers match GridJobs; capabilities are explicit, never inferred from MAC.
namespace GridScheduler {
enum Role : uint8_t { Standby=0, Wifi2G=1, Wifi5G=2, Ble=3 };
enum Profile : uint8_t { Idle=0, GridRun=1, RFIntel=2, NetIntel=3, GhostSignal=4 };
constexpr unsigned MaxNodes=6;
constexpr uint8_t roleBit(Role r){return r==Standby?0:uint8_t(1u<<(unsigned(r)-1));}
constexpr uint8_t All=7;
// primary: role bits whose minima are filled before any other minimum when
// workers are short (e.g. GRID RUN keeps Wi-Fi coverage ahead of BLE).
struct Demand {
 uint8_t minimum[3];
 uint8_t weight[3];
 uint8_t primary;
};
// Wi-Fi profiles weight 5 GHz slightly above 2.4 GHz (6 vs 5): the CYD already
// scans 2.4 GHz locally and 5 GHz has far more channels, so a single surplus
// collector goes to 5 GHz (three workers: 1/2/0); larger surpluses still split
// evenly (six workers: 3/3/0).
inline Demand demand(Profile profile,bool gridBle=true){
 switch(profile){
 case GridRun:return Demand{{1,1,uint8_t(gridBle?1:0)},{5,6,uint8_t(gridBle?3:0)},uint8_t(roleBit(Wifi2G)|roleBit(Wifi5G))};
 case RFIntel:case NetIntel:return Demand{{1,1,0},{5,6,0},0};
 case GhostSignal:return Demand{{0,0,1},{0,0,1},0};
 default:return Demand{{1,1,1},{1,1,1},0};
 }
}
struct Worker {uint64_t id=0;uint8_t capabilities=0;Role current=Standby;};
struct Plan {
 Role roles[MaxNodes]={};
 uint8_t counts[3]={};
 uint8_t unmetMask=0;
 bool valid=false;
};
struct Score {unsigned primary=0,covered=0,used=0,extra=0,retained=0;};
inline bool better(const Score& a,const Score& b){
 if(a.primary!=b.primary)return a.primary>b.primary;
 if(a.covered!=b.covered)return a.covered>b.covered;
 if(a.used!=b.used)return a.used>b.used;
 if(a.extra!=b.extra)return a.extra>b.extra;
 return a.retained>b.retained;
}
// Exhaustive bounded 4^6 search. Primary-role coverage, then total coverage,
// precede utilization and weighted proportional balance, then minimize churn.
// Stable ID-order tie break.
// A plan is not a lease: integration must fence old assignments on renewal.
inline Plan allocate(const Worker* workers,size_t n,const Demand& d){
 Plan best; if(n>MaxNodes||(!workers&&n))return best;
 for(unsigned i=0;i<3;++i)if(d.minimum[i]>MaxNodes||d.weight[i]>MaxNodes||(!d.weight[i]&&d.minimum[i]))return best;
 if(d.primary&~All)return best;
 for(size_t i=0;i<n;++i){
  if(!workers[i].id||(workers[i].capabilities&~All)||workers[i].current>Ble)return best;
  for(size_t j=0;j<i;++j)if(workers[i].id==workers[j].id)return best;
 }
 // Sort indices by ID so equivalent plans do not depend on discovery order.
 size_t order[MaxNodes]={};
 for(size_t i=0;i<n;++i){size_t j=i;while(j&&workers[order[j-1]].id>workers[i].id){order[j]=order[j-1];--j;}order[j]=i;}
 Score bestScore{};
 const unsigned combinations=1u<<(2*n);
 for(unsigned code=0;code<combinations;++code){
  Plan p;Score s;bool allowed=true;
  for(size_t k=0;k<n;++k){
   const size_t i=order[k];const Role r=Role((code>>(2*k))&3u);p.roles[i]=r;
   if(r!=Standby){
    const unsigned j=unsigned(r)-1;
    if(!(workers[i].capabilities&roleBit(r))||!d.weight[j]){allowed=false;break;}
    ++p.counts[j];++s.used;
   }
   if(r==workers[i].current)++s.retained;
  }
  if(!allowed)continue;
  for(unsigned j=0;j<3;++j){
   const unsigned c=p.counts[j],m=d.minimum[j];
   s.covered+=c<m?c:m;
   if(d.primary&(1u<<j))s.primary+=c<m?c:m;
   if(c<m)p.unmetMask|=1u<<j;
   // Diminishing marginal utility for additional workers; exact integer
   // scaling for weights 1..6 and counts <=6.
   for(unsigned k=m;k<c;++k)s.extra+=60u*d.weight[j]/(k+1);
  }
  p.valid=true;
  if(!best.valid||better(s,bestScore)){best=p;bestScore=s;}
 }
 return best;
}
}
