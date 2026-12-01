#pragma once
#include <stdint.h>
namespace FGGhostLabels {
// Small offline subset of Bluetooth SIG assigned company identifiers.
// These describe the advertised company ID, not verified device manufacture.
inline const char* company(uint16_t id){
 switch(id){
  case 0x0000:return "Ericsson";
  case 0x0001:return "Nokia";
  case 0x0002:return "Intel";
  case 0x0006:return "Microsoft";
  case 0x0008:return "Motorola";
  case 0x000D:return "Texas Instruments";
  case 0x000F:return "Broadcom";
  case 0x0025:return "NXP";
  case 0x0030:return "STMicroelectronics";
  case 0x004C:return "Apple";
  case 0x0059:return "Nordic Semiconductor";
  case 0x005D:return "Realtek";
  case 0x0075:return "Samsung";
  case 0x00E0:return "Google";
  default:return nullptr;
 }
}
// Only infer the advertised service capability. Generic services provide no class.
inline const char* capability(uint16_t id){
 switch(id){
  case 0x1809:return "TEMPERATURE";
  case 0x180D:return "HEART RATE";
  case 0x1812:return "HID INPUT";
  case 0x181A:return "ENV SENSING";
  case 0x1826:return "FITNESS";
  default:return nullptr;
 }
}
}
