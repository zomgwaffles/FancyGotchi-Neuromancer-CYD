#include "fg_ghost_labels.h"
#include <assert.h>
#include <string.h>
#include <stdio.h>
int main(){
 using namespace FGGhostLabels;
 assert(!strcmp(company(0x004c),"Apple"));
 assert(!strcmp(company(0x0000),"Ericsson"));
 assert(!strcmp(company(0x0059),"Nordic Semiconductor"));
 assert(!strcmp(company(0x0075),"Samsung"));
 assert(!strcmp(company(0x00e0),"Google"));
 assert(company(0xffff)==nullptr);
 assert(!strcmp(capability(0x181a),"ENV SENSING"));
 assert(!strcmp(capability(0x1812),"HID INPUT"));
 assert(capability(0x180f)==nullptr);
 assert(capability(0x1800)==nullptr);
 assert(capability(0xffff)==nullptr);
 puts("GHOST LABELS: 11 assertions passed");
}
