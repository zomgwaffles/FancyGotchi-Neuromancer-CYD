#pragma once
#include "job_protocol.h"
constexpr char SURVEY_UPLOAD[]="7a3c2a05-cc51-4c50-9a11-706169726564";
constexpr char SURVEY_ACK[]="7a3c2a06-cc51-4c50-9a11-706169726564";
constexpr unsigned GRID_CAP=128, GRID_PAGE=3;
constexpr uint32_t GRID_RETAIN_MS=60000;
struct __attribute__((packed)) GridBleRecord {
 uint8_t address[6]={},addressType=0; int8_t rssi=0;
 uint8_t flags=0; uint16_t manufacturer=0; char name[25]={}; uint8_t service[16]={};
};
static_assert(sizeof(GridBleRecord)==52,"BLE layout");
static constexpr unsigned GRID_RECORD_BYTES=sizeof(GridBleRecord);
struct __attribute__((packed)) SurveyUpload {
 uint8_t magic=0xd1,version=1,role=0,count=0,truncated=0;
 uint64_t node=0,session=0,jobNonce=0,survey=0,nonce=0;
 uint32_t scanMs=0;
 uint16_t total=0,offset=0,filtered=0;
 uint8_t data[GRID_PAGE][GRID_RECORD_BYTES]={};
 uint8_t tag[16]={};
};
struct __attribute__((packed)) SurveyAck {
 uint8_t magic=0xd2,version=1,role=0,complete=0;
 uint64_t node=0,session=0,jobNonce=0,survey=0,nonce=0;
 uint16_t total=0,next=0;
 uint8_t tag[16]={};
};
static_assert(sizeof(SurveyUpload)==227,"upload layout");
static_assert(sizeof(SurveyAck)==64,"ack layout");
inline bool gridBleValid(const GridBleRecord& r){
 bool nz=false;for(auto b:r.address)nz|=b!=0;
 return nz&&r.addressType<=3&&r.rssi<=0&&r.rssi>=-127&&!(r.flags&~3u)&&r.name[24]==0;
}
inline bool gridBleSame(const GridBleRecord& a,const GridBleRecord& b){return a.addressType==b.addressType&&!memcmp(a.address,b.address,6);}
inline bool gridRecordValid(uint8_t role,const uint8_t* data){
 if(role==GridJobs::BLE_SCAN){GridBleRecord r;memcpy(&r,data,sizeof(r));return gridBleValid(r);}
 DualAP r;memcpy(&r,data,sizeof(r));
 return dualAPValid(r)&&((role==GridJobs::WIFI_2G&&r.channel<=14)||(role==GridJobs::WIFI_5G&&r.channel>14));
}
