#pragma once
// Small, portable NMEA 0183 parser. No ESP-specific dependencies: testable on PC.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

namespace FGNmea {
struct Fix {
  bool position=false, timeValid=false, altitudeValid=false;
  double latitude=0, longitude=0;
  float altitudeM=0, speedKph=0;
  uint8_t satellites=0, satellitesInView=0, strongestCn0=0;
  uint32_t lastGsvMs=0;
  char utc[20] = {}; // YYYY-MM-DD HH:MM:SS in UTC, never device uptime
  uint32_t lastRmcMs=0, lastGgaMs=0;
};
class Parser {
  char line_[104] = {};
  uint8_t used_=0;
  Fix fix_;
  uint8_t gsvNext_=0,gsvTotal_=0,gsvView_=0,gsvPeak_=0;
  char gsvTalker_[2]={};
  static bool parseCoord(const char* s, const char* dir, bool latitude, double& out) {
    if (!s || !*s || !dir || !*dir) return false;
    char* end=nullptr;
    double n=strtod(s,&end);
    if (end==s || *end!='\0' || !isfinite(n)) return false;
    int deg=(int)(n/100.0); double minutes=n-(deg*100.0);
    if (minutes<0 || minutes>=60 || deg>(latitude?90:180)) return false;
    double r=deg+minutes/60.0;
    if ((latitude && (*dir=='S')) || (!latitude && *dir=='W')) r=-r;
    else if (*dir!=(latitude?'N':'E')) return false;
    if (fabs(r)>(latitude?90.0:180.0)) return false;
    out=r; return true;
  }
  static bool dateTime(const char* d,const char* t,char out[20]) {
    if (!d || strlen(d)!=6 || !t || strlen(t)<6) return false;
    for (int i=0;i<6;i++) if(d[i]<'0'||d[i]>'9'||t[i]<'0'||t[i]>'9')return false;
    int yy=(d[4]-'0')*10+d[5]-'0', mm=(d[2]-'0')*10+d[3]-'0';
    int dd=(d[0]-'0')*10+d[1]-'0', hh=(t[0]-'0')*10+t[1]-'0';
    int mn=(t[2]-'0')*10+t[3]-'0', ss=(t[4]-'0')*10+t[5]-'0';
    if(mm<1||mm>12||dd<1||dd>31||hh>23||mn>59||ss>60)return false;
    int year=yy>=80?1900+yy:2000+yy;
    // Avoid snprintf to keep header portable and lightweight.
    char b[20]={'0','0','0','0','-','0','0','-','0','0',' ','0','0',':','0','0',':','0','0',0};
    b[0]='0'+year/1000%10;b[1]='0'+year/100%10;b[2]='0'+year/10%10;b[3]='0'+year%10;
    b[5]='0'+mm/10;b[6]='0'+mm%10;b[8]='0'+dd/10;b[9]='0'+dd%10;
    b[11]='0'+hh/10;b[12]='0'+hh%10;b[14]='0'+mn/10;b[15]='0'+mn%10;
    b[17]='0'+ss/10;b[18]='0'+ss%10;
    memcpy(out,b,20);return true;
  }
  void process(uint32_t now) {
    if (used_<9 || line_[0]!='$') return;
    char *star=strchr(line_,'*'); if (!star || strlen(star)!=3) return;
    uint8_t checksum=0;
    for(char *p=line_+1;p<star;++p)checksum^=(uint8_t)*p;
    char *end=nullptr; unsigned long check=strtoul(star+1,&end,16);
    if(end!=star+3 || check>255 || checksum!=check)return;
    *star=0;
    char *fields[18]={};size_t count=0;
    fields[count++]=line_+1;
    for(char*p=line_+1;*p && count<18;++p)if(*p==','){*p=0;fields[count++]=p+1;}
    if(strlen(fields[0])!=5)return;
    const char*type=fields[0]+2;
    if(strcmp(type,"RMC")==0 && count>=10) {
      char utc[20];
      bool timeOk=dateTime(fields[9],fields[1],utc);
      if(timeOk){memcpy(fix_.utc,utc,20);fix_.timeValid=true;}
      else fix_.timeValid=false;
      double lat=0,lon=0;
      bool good=fields[2][0]=='A' && parseCoord(fields[3],fields[4],true,lat) &&
                parseCoord(fields[5],fields[6],false,lon) && timeOk;
      if(good){fix_.latitude=lat;fix_.longitude=lon;fix_.lastRmcMs=now;}
      fix_.position=good;
      char*spdEnd=nullptr;float knots=strtof(fields[7],&spdEnd);
      if(fields[7][0] && spdEnd!=fields[7] && *spdEnd==0 && isfinite(knots) && knots>=0)
        fix_.speedKph=knots*1.852f;
    } else if(strcmp(type,"GSV")==0 && count>=4) {
      // Publish only a complete, ordered GSV cycle from one talker.
      // Multi-constellation receivers may report separate cycles; do not sum them.
      const int total=atoi(fields[1]), part=atoi(fields[2]), view=atoi(fields[3]);
      if(total<1||total>32||part<1||part>total||view<0||view>99)return;
      if(part==1){gsvNext_=1;gsvTotal_=total;gsvView_=view;gsvPeak_=0;memcpy(gsvTalker_,fields[0],2);}
      if(part!=gsvNext_||total!=gsvTotal_||memcmp(gsvTalker_,fields[0],2)){gsvNext_=0;return;}
      for(size_t i=7;i<count;i+=4){
        char* end=nullptr;long cn=strtol(fields[i],&end,10);
        if(end!=fields[i]&&!*end&&cn>0&&cn<=99&&cn>gsvPeak_)gsvPeak_=cn;
      }
      ++gsvNext_;
      if(part==total){fix_.satellitesInView=gsvView_;fix_.strongestCn0=gsvPeak_;fix_.lastGsvMs=now;gsvNext_=0;}
    } else if(strcmp(type,"GGA")==0 && count>=10) {
      char*endQual=nullptr;unsigned long quality=strtoul(fields[6],&endQual,10);
      if(endQual!=fields[6] && *endQual==0 && quality>0) {
        fix_.lastGgaMs=now;
        char*endSat=nullptr;unsigned long sats=strtoul(fields[7],&endSat,10);
        if(endSat!=fields[7] && *endSat==0)fix_.satellites=(uint8_t)(sats>99?99:sats);
        char*endAlt=nullptr;double alt=strtod(fields[9],&endAlt);
        fix_.altitudeValid=endAlt!=fields[9] && *endAlt==0 && isfinite(alt) &&
          count>10 && strcmp(fields[10],"M")==0;
        if(fix_.altitudeValid)fix_.altitudeM=(float)alt;
      } else {fix_.altitudeValid=false;fix_.satellites=0;}
    }
  }
public:
  void feed(char c,uint32_t now) {
    if(c=='$'){used_=0;line_[used_++]=c;return;}
    if(!used_)return;
    if(c=='\n') {line_[used_]=0;process(now);used_=0;return;}
    if(c=='\r')return;
    if(used_<sizeof(line_)-1)line_[used_++]=c;
    else used_=0;
  }
  const Fix& fix() const {return fix_;}
  bool fresh(uint32_t now,uint32_t ageMs=5000) const {
    return fix_.position && fix_.timeValid && fix_.lastRmcMs!=0 &&
           (uint32_t)(now-fix_.lastRmcMs)<=ageMs;
  }
};
}
