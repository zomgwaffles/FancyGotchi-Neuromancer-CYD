#pragma once
#include <Arduino.h>
namespace FGAPDB {
struct Status {
  uint32_t uniqueCommitted=0;
  uint32_t recordsCommitted=0;
  uint32_t newThisBoot=0;
  uint32_t openNewThisBoot=0;
  uint32_t ioErrors=0;
  uint32_t queueDrops=0;
  bool mounted=false;
  bool fault=false;
};
void begin();
void tick();
Status status();
}
