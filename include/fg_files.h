#pragma once
#include <Arduino.h>
namespace FGFiles {
  struct Entry {char name[25]={}; uint32_t bytes=0;};
  struct Status {bool present=false; uint8_t count=0; uint8_t selected=0; bool more=false; uint32_t totalBytes=0; uint32_t errors=0; uint64_t cardBytes=0; uint64_t usedBytes=0;};
  void begin();
  void tick(bool onFilePage);
  void refresh();
  bool isCsv(const char* name);
  bool removeCsv(const char* name);
  void next();
  Status snapshot();
  bool selected(Entry& out);
  bool at(uint8_t index, Entry& out);
}
