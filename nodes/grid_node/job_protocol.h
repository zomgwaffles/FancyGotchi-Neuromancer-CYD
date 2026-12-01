#pragma once
#include "array_gatt.h"
#include "job_registry.h"
#include <esp_random.h>
constexpr uint8_t JOB_BRIDGE_KIND=20;
constexpr char JOB_SERVICE[]="7a3c2a01-cc51-4c50-9a11-706169726564";
constexpr char JOB_CHALLENGE[]="7a3c2a02-cc51-4c50-9a11-706169726564";
constexpr char JOB_REQUEST[]="7a3c2a03-cc51-4c50-9a11-706169726564";
constexpr char JOB_REPLY[]="7a3c2a04-cc51-4c50-9a11-706169726564";
struct __attribute__((packed)) JobChallenge {uint64_t session=0,challenge=0;};
struct __attribute__((packed)) JobRequest {
 uint8_t magic=0xc1,version=1;
 uint64_t bridge=0,node=0,session=0,challenge=0,nonce=0;
 uint8_t tag[16]={};
};
struct __attribute__((packed)) JobReply {
 uint8_t magic=0xc2,version=1,role=0,status=0;
 uint64_t bridge=0,node=0,session=0,challenge=0,nonce=0;
 uint32_t leaseMs=0;
 uint8_t tag[16]={};
};
static_assert(sizeof(JobRequest)==58,"job request layout");
static_assert(sizeof(JobReply)==64,"job reply layout");
inline uint64_t jobRandom(){uint64_t x=((uint64_t)esp_random()<<32)|esp_random();return x?x:1;}
