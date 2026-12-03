#pragma once
#include <stdint.h>
#include <stddef.h>
#include "grid_cyd_records.h"
namespace FGArrayRecords {
constexpr unsigned RecordBytes=52;
// Protocol v2 per-entry reads (GridCydRecords facade over the CYD cache); every
// consumer reads per worker snapshot (P5.2F F5). roleMask: bit role-1, so
// 1 = 2.4 GHz, 2 = 5 GHz, 4 = BLE. Each call takes the cache lock briefly.
// entries(): every cached snapshot of roleMask (bit role-1), sorted by worker,
// with live age. entryRecord(): false once that snapshot is replaced.
unsigned entries(uint8_t roleMask,GridCydRecords::Snapshot* out,unsigned cap);
bool entryRecord(const GridCydRecords::Snapshot& s,uint16_t index,uint8_t (&out)[RecordBytes]);
GridIngest::RoleStatus coverage(uint8_t role);
GridProfile::State window();
}
