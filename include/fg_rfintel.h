#pragma once
#include "fg_rfintel_model.h"
#include "fg_core.h"
namespace FGRFIntel {
// Main-loop only. Refresh once per second; never called from radio callbacks.
// The source ages are snapshot ages, NOT geolocation-quality observation times.
void tick();
Summary status();
size_t copyAccessPoints(FGAccessPoint* out,size_t capacity);
}
