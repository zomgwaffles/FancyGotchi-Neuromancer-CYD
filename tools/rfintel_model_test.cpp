#include "fg_rfintel_model.h"
#include <cassert>
struct Survey {bool valid;unsigned bridge,session,owner,survey,count;bool truncated;};
int main(){
 FGRFIntel::WifiUnion<2> u{};
 uint8_t a[6]={2,1,2,3,4,5},b[6]={2,1,2,3,4,6},c[6]={2,1,2,3,4,7};
 assert(u.add(a));assert(!u.add(a));assert(u.add(b));assert(u.count==2);
 assert(!u.add(c)&&u.overflow);u.clear();assert(u.count==0&&!u.overflow&&u.add(c));
 assert(FGRFIntel::fresh(30000)&&!FGRFIntel::fresh(30001));
 Survey s{true,1,2,3,4,0,false};auto t=s;assert(FGRFIntel::sameSurvey(s,t));
 ++t.survey;assert(!FGRFIntel::sameSurvey(s,t));t=s;t.valid=false;assert(!FGRFIntel::sameSurvey(s,t));
 t=s;t.truncated=true;assert(!FGRFIntel::sameSurvey(s,t));
}
