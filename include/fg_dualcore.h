#pragma once
#include <Arduino.h>
#include "fg_dual_survey.h"
namespace FGDualCore {
enum class LinkState:uint8_t { Off, Paused, Connecting, Retrying, Linked, Fault };
struct Status { bool enabled=false, ready=false; uint32_t count=0, lastSeen=0; int rssi=0; bool keyReady=false, verified=false, scanOk=false, dualBand=false; uint16_t ap24=0, ap5=0; uint32_t reports=0, reportAt=0; LinkState link=LinkState::Off; const char* reason="OFF"; uint32_t retryMs=0; };
// Verified summary only: not imported RF records.
struct ArraySlot {uint64_t owner=0;uint32_t ageMs=0;uint16_t records=0;bool complete=false,truncated=false;};
// slots[]: first worker per role (lowest id) from the last v2 host reply.
// assigned: roles with a worker. v2 fields: whole-array view for F5.
struct ArrayStatus {bool verified=false,busy=false,guard=false,settled=false;uint64_t bridge=0;uint32_t ageMs=0;uint8_t assigned=0;ArraySlot slots[3];
 uint8_t workers=0,desired=0,effective=0,unmet=0,window=0;uint32_t epoch=0;};
ArrayStatus arrayStatus();
// Main-loop storage scheduling: true until the host worker releases its BLE resources.
bool transferBusy();
struct SurveyStatus {
 bool busy=false, fresh=false, truncated=false;
 uint16_t count=0, ap24=0, ap5=0;
 uint32_t epoch=0, seq=0, completed=0, errors=0, ageMs=0,durationMs=0;
};
SurveyStatus surveyStatus();
size_t copySurvey(DualAP* out,size_t capacity);
// Copy one record only if the requested snapshot is still current and fresh.
bool surveyRecord(uint32_t epoch,uint32_t seq,uint16_t index,DualAP& out);
struct GhostStatus {uint32_t advertisements=0, manufacturer=0, strong=0, medium=0, weak=0; bool listening=false;};
void setGhostEnabled(bool on);
void resetGhost();
GhostStatus ghostStatus();
// Desired array profile from the CYD UI, every main-loop pass: active GRID
// RUN, its BLE option, and windowPage(toolPage). Cheap when unchanged.
void setSelection(bool runActive,bool gridBle,uint8_t windowPage);
void begin();
bool autoEnabled();
bool setAutoEnabled(bool on);
void maintain(bool allowed);
void start();
void stop();
void tick();
Status status();
}
