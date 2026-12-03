#pragma once
#include <stdint.h>
#include <stddef.h>
#include "grid_cyd_records.h"
namespace FGArrayRecords {
constexpr unsigned RecordBytes=52;
// P5.2F F4 compatibility view for the per-role consumers (converted in F5):
// role 1=2.4 GHz, 2=5 GHz, 3=BLE; the newest cached snapshot of that role.
// owner is the worker id. Atomic identity-checked reads; no logging.
struct Snapshot {uint64_t bridge=0,session=0,owner=0,survey=0;uint32_t ageMs=0;uint16_t count=0;bool valid=false,truncated=false;};
Snapshot status(uint8_t role);
bool record(uint8_t role,const Snapshot& expected,uint16_t index,uint8_t (&out)[RecordBytes]);

// Protocol v2 per-entry reads (GridCydRecords facade over the CYD cache).
// entries(): every cached snapshot of roleMask (bit role-1), sorted by worker,
// with live age. entryRecord(): false once that snapshot is replaced.
unsigned entries(uint8_t roleMask,GridCydRecords::Snapshot* out,unsigned cap);
bool entryRecord(const GridCydRecords::Snapshot& s,uint16_t index,uint8_t (&out)[RecordBytes]);
GridIngest::RoleStatus coverage(uint8_t role);
GridProfile::State window();
}
