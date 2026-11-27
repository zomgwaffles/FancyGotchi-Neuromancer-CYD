#pragma once
#include <stddef.h>
#include <stdint.h>

// Passive 802.11 WPA/WPA2 four-way EAPOL-Key completeness tracker.
// This checks packet structure, direction, replay counters and observed
// four-message sequence, NOT cryptographic MIC validity or password recovery.
namespace FGHandshake {
struct Status { uint32_t eapolKey = 0, partial = 0, complete = 0, rejected = 0; };
using IntelObserver = void (*)(const uint8_t bssid[6], uint8_t level);
void setIntelObserver(IntelObserver observer);
void acceptSaved(const uint8_t* bytes, size_t len, size_t originalLen, uint32_t receivedMs);
bool takeCompleted(uint8_t ap[6]);
Status status();
void reset();
}
