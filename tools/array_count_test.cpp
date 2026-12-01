#include "fg_array_count.h"
#include <assert.h>
using namespace FGArrayCount;
int main(){Key keys[2]{},a{},b{},c{};size_t n=0;
assert(parseOwned("12:34:56:78:9A:BC,0",a));assert(a.bytes[0]==0xbc&&a.bytes[5]==0x12&&a.bytes[6]==0);
assert(parseOwned("12:34:56:78:9A:BC,1",b));assert(!parseOwned("00:00:00:00:00:00,0",c));assert(!parseOwned("12:34:56:78:9A:BC,4",c));assert(!parseOwned("12:34:56:78:9A:BC,0x",c));
assert(parseOwned("12:34:56:78:9A:BD,0",c));assert(insert(keys,2,n,a)==2);assert(insert(keys,2,n,a)==1);assert(insert(keys,2,n,b)==2);assert(insert(keys,2,n,c)==0&&n==2);
Cursor cur;FGArrayRecords::Snapshot s;s.valid=true;s.bridge=1;s.session=2;s.owner=3;s.survey=4;s.count=2;cur.sync(s);assert(cur.pending(s));cur.offset=1;cur.sync(s);assert(cur.offset==1);cur.skip(s);assert(!cur.pending(s));s.survey=5;cur.sync(s);assert(cur.offset==0&&cur.pending(s));s.session=3;assert(!cur.pending(s));cur.sync(s);assert(cur.pending(s));s.valid=false;assert(!cur.pending(s));}
