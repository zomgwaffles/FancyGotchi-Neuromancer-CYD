#pragma once
#include "array_protocol.h"
#include <cstring>
// Authenticated GATT survey pull. Bounded volatile public AP metadata only.
// Scan interval is reported, not an invented per-AP observation timestamp.
constexpr char DUAL_SURVEY_SERVICE[]="7a3c2801-cc51-4c50-9a11-706169726564";
constexpr char DUAL_SURVEY_REQUEST[]="7a3c2802-cc51-4c50-9a11-706169726564";
constexpr char DUAL_SURVEY_REPLY[]="7a3c2803-cc51-4c50-9a11-706169726564";
constexpr unsigned DUAL_MAX_AP=128, DUAL_PAGE_AP=8;
struct __attribute__((packed)) DualAP {
  uint8_t bssid[6]={};
  char ssid[33]={};
  int8_t rssi=0;
  uint8_t channel=0;
};
struct __attribute__((packed)) DualRequest {
  uint8_t magic=0xa1,version=1;
  uint32_t epoch=0,seq=0;
  uint64_t node=0;
  uint64_t nonce=0;
  uint16_t offset=0;
  uint8_t tag[16]={};
};
struct __attribute__((packed)) DualPage {
  uint8_t magic=0xa2,version=1;
  uint32_t epoch=0,seq=0;
  uint64_t nonce=0;
  uint32_t ageMs=0,durationMs=0;
  uint16_t total=0,offset=0;
  uint8_t count=0, truncated=0;
  DualAP ap[DUAL_PAGE_AP]={};
  uint8_t tag[16]={};
};
static_assert(sizeof(DualPage)<=512,"GATT attribute limit");
template<class T> inline bool dualSurveyMac(const T& p,uint8_t mac[32]){
  if(!ARRAY_KEY_READY)return false;
  const auto* md=mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  return md && mbedtls_md_hmac(md,FG_DUAL_KEY,sizeof(FG_DUAL_KEY),
    reinterpret_cast<const uint8_t*>(&p),offsetof(T,tag),mac)==0;
}
template<class T> inline bool dualSurveySign(T& p){
  uint8_t mac[32];if(!dualSurveyMac(p,mac))return false;
  memcpy(p.tag,mac,sizeof(p.tag));return true;
}
template<class T> inline bool dualSurveyVerify(const T& p){
  uint8_t mac[32];if(!dualSurveyMac(p,mac))return false;
  uint8_t diff=0;for(unsigned i=0;i<sizeof(p.tag);++i)diff|=mac[i]^p.tag[i];
  return diff==0;
}
inline bool dualAPValid(const DualAP& ap){
  bool nonzero=false;for(auto b:ap.bssid)nonzero|=b!=0;
  return nonzero && !(ap.bssid[0]&1) && ap.channel>=1 && ap.channel<=177 &&
    ap.rssi<=0 && ap.ssid[32]==0;
}
