/* An object released while locked leaves no lock entry behind (drop_mappings): the next object at the same address
 * gets a lock entry as usual, its guest copy is freed, and other objects keep their locks. Built by test_dxvk_release_locked.py
 * from sections of the production bridge.cpp; it covers the entries, not the native lock calls. */
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <new>
#include <stdexcept>
#include <utility>
#define check(value) do { if(!(value)) { fprintf(stderr,"check line %d: %s\n",__LINE__,#value);exit(3); } } while(0)
static int live,logged;
#include "release_locked_actual.inc"
int main() {
  int objects[3];uint8_t native[64]={};
  auto lock=[&](int i,uint32_t level){Mapping m{};m.guest=guest_address(native);++live;retain_mapping({&objects[i],level},m);};
  lock(0,0);lock(1,0);lock(1,3);lock(2,0);check(live==4);
  bool refused=false;try{lock(1,0);}catch(const std::runtime_error&){refused=true;}
  check(refused&&live==4);
  drop_mappings(&objects[1]);
  check(live==2&&logged==2&&mappings.size()==2&&mappings.count({&objects[0],0u})&&mappings.count({&objects[2],0u}));
  lock(1,0);check(live==3);              /* a new object at the released address */
  drop_mappings(&objects[1]);drop_mappings(&objects[1]);check(live==2);
  puts("release while locked: ok");
}
