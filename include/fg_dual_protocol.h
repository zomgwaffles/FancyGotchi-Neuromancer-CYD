#pragma once
#include <stdint.h>
#include <stddef.h>
#include <mbedtls/md.h>
#if __has_include("dualcore_key.local.h")
#include "dualcore_key.local.h"
#define FG_DUAL_KEY_READY 1
#else
#define FG_DUAL_KEY_READY 0
static const uint8_t FG_DUAL_KEY[32]={};
#endif
// Private experimental manufacturer payload; aggregate scan counts only.
// 0xffff is reserved for internal testing, not a registered company identifier.
struct __attribute__((packed)) DualReport {
  uint16_t company=0xffff;
  uint8_t magic=0xd7,version=1;
  uint32_t epoch=0,seq=0;
  uint16_t ap24=0,ap5=0;
  uint8_t flags=0; // 1=successful survey, 2=auto-band configuration accepted
  uint8_t tag[8]={};
};
static_assert(sizeof(DualReport)==25,"BLE report size");
inline bool dualMac(const DualReport& r,uint8_t out[32]){
  if(!FG_DUAL_KEY_READY)return false;
  const auto* md=mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
  return md && mbedtls_md_hmac(md,FG_DUAL_KEY,sizeof(FG_DUAL_KEY),
    reinterpret_cast<const uint8_t*>(&r),offsetof(DualReport,tag),out)==0;
}
inline bool dualSign(DualReport& r){
  uint8_t mac[32];if(!dualMac(r,mac))return false;
  for(unsigned i=0;i<8;++i)r.tag[i]=mac[i];return true;
}
inline bool dualVerify(const DualReport& r){
  if(r.company!=0xffff||r.magic!=0xd7||r.version!=1||!r.epoch||!r.seq||(r.flags&~3))return false;
  uint8_t mac[32];if(!dualMac(r,mac))return false;
  uint8_t diff=0;for(unsigned i=0;i<8;++i)diff|=mac[i]^r.tag[i];return diff==0;
}
