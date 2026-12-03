#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
#include <mbedtls/md.h>
// P5.2F protocol v2 message authentication. Include AFTER the local pairing
// key header that declares FG_DUAL_KEY (dualcore_key.local.h via
// array_protocol.h on the C5 boards, fg_dual_protocol.h on the CYD). No key
// material here, nothing logged.
//
// tag = first sizeof(tag) bytes of HMAC-SHA256(FG_DUAL_KEY, every byte before
// tag): 16 bytes for v2 messages, 8 for the advert (same rule as the v1
// ArrayMsg advert). Each v2 message has its own magic + version 2, so a tag
// never verifies across message types or protocol versions.
namespace GridV2Mac {
template<class T> inline bool digest(const T& p,bool ready,uint8_t (&d)[32]){
 if(!ready)return false;
 const auto* md=mbedtls_md_info_from_type(MBEDTLS_MD_SHA256);
 return md&&mbedtls_md_hmac(md,FG_DUAL_KEY,sizeof(FG_DUAL_KEY),reinterpret_cast<const uint8_t*>(&p),offsetof(T,tag),d)==0;
}
template<class T> inline bool sign(T& p,bool ready){
 static_assert(sizeof(p.tag)<=32,"tag length");
 uint8_t d[32];if(!digest(p,ready,d))return false;
 memcpy(p.tag,d,sizeof(p.tag));return true;
}
// Constant-time compare.
template<class T> inline bool verify(const T& p,bool ready){
 uint8_t d[32];if(!digest(p,ready,d))return false;
 uint8_t diff=0;for(unsigned i=0;i<sizeof(p.tag);++i)diff|=uint8_t(p.tag[i]^d[i]);
 return diff==0;
}
}
