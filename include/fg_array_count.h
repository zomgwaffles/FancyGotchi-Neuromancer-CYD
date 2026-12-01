#pragma once
#include "fg_array_records.h"
#include <stdint.h>
#include <stddef.h>
#include <string.h>
namespace FGArrayCount {
inline bool same(const FGArrayRecords::Snapshot& a,const FGArrayRecords::Snapshot& b){return a.bridge==b.bridge&&a.session==b.session&&a.owner==b.owner&&a.survey==b.survey;}
struct Cursor {
 FGArrayRecords::Snapshot id{};uint16_t offset=0;
 void sync(const FGArrayRecords::Snapshot& s){if(s.valid&&(!id.valid||!same(id,s))){id=s;offset=0;}}
 bool pending(const FGArrayRecords::Snapshot& s)const{return s.valid&&id.valid&&same(id,s)&&offset<s.count;}
 void skip(const FGArrayRecords::Snapshot& s){sync(s);if(s.valid)offset=s.count;}
};
struct Key {uint8_t bytes[7]={};};
inline bool contains(const Key* keys,size_t n,const Key& key){for(size_t i=0;i<n;++i)if(!memcmp(keys[i].bytes,key.bytes,7))return true;return false;}
// Return 0 when full, 1 when already seen, 2 for new. Exact, no probabilistic counts.
inline int insert(Key* keys,size_t capacity,size_t& n,const Key& key){if(contains(keys,n,key))return 1;if(n>=capacity)return 0;keys[n++]=key;return 2;}
inline int nibble(char c){return c>='0'&&c<='9'?c-'0':c>='A'&&c<='F'?c-'A'+10:c>='a'&&c<='f'?c-'a'+10:-1;}
// Canonical display order, comma then numeric NimBLE address type.
inline bool parseOwned(const char* line,Key& k){if(!line||strlen(line)!=19||line[17]!=','||line[18]<'0'||line[18]>'3')return false;Key out{};bool nz=false;for(unsigned i=0;i<6;++i){const int h=nibble(line[i*3]),l=nibble(line[i*3+1]);if(h<0||l<0||(i<5&&line[i*3+2]!=':'))return false;out.bytes[5-i]=(uint8_t)((h<<4)|l);nz|=out.bytes[5-i]!=0;}if(!nz)return false;out.bytes[6]=line[18]-'0';k=out;return true;}
}
