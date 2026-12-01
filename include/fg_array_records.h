#pragma once
#include <stdint.h>
#include <stddef.h>
namespace FGArrayRecords {
constexpr unsigned RecordBytes=52;
struct Snapshot {uint64_t bridge=0,session=0,owner=0,survey=0;uint32_t ageMs=0;uint16_t count=0;bool valid=false,truncated=false;};
// Role 1=2.4 GHz, 2=5 GHz, 3=BLE. Atomic identity-checked reads; no logging.
Snapshot status(uint8_t role);
bool record(uint8_t role,const Snapshot& expected,uint16_t index,uint8_t (&out)[RecordBytes]);
}
