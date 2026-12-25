#pragma once
#include <stdint.h>
#include <string.h>

struct ControlCommand {
  int version;
  const char *id, *device, *boot, *connection, *action;
  int64_t issued, expires;
  bool dryRun;
};
struct CommandGuard {
  // Fail closed when full; never evict an ID and accidentally replay it in this boot.
  char seen[128][37]{};
  unsigned count = 0;
  static bool uuid(const char *s) {
    if (strlen(s) != 36) return false;
    for (unsigned i=0;i<36;i++) {
      if(i==8||i==13||i==18||i==23){if(s[i]!='-')return false;}
      else if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f')))return false;
    }
    return true;
  }
  const char *accept(const ControlCommand &c, const char *device, const char *boot,
                     const char *connection, int64_t now, bool clockValid, bool retained, bool dup) {
    if(retained)return "REJECTED_RETAINED";
    if(dup)return "REJECTED_DUP_FLAG";
    if(!clockValid)return "REJECTED_CLOCK";
    if(c.version!=1||!uuid(c.id))return "REJECTED_FORMAT";
    if(strcmp(c.device,device))return "REJECTED_TARGET";
    if(strcmp(c.boot,boot))return "REJECTED_BOOT";
    if(strcmp(c.connection,connection))return "REJECTED_CONNECTION";
    if(strcmp(c.action,"OFF")&&strcmp(c.action,"FAN_ON"))return "REJECTED_ACTION";
    if(c.issued<=0||c.expires<=c.issued||c.expires-c.issued>15000||c.issued>now+2000||now>=c.expires)
      return "REJECTED_TIME";
    for(unsigned i=0;i<count;i++)if(!strcmp(seen[i],c.id))return "REJECTED_DUPLICATE";
    if(count>=128)return "REJECTED_CAPACITY";
    strcpy(seen[count++],c.id); // Mark BEFORE any possible side effect.
    return nullptr;
  }
};

inline bool commandGuardSelfTest() {
  CommandGuard g;
  ControlCommand c{1,"11111111-1111-4111-8111-111111111111","d","b","c","OFF",100000,110000,true};
  auto check=[&](const char *expected,bool clock=true,bool retain=false,bool dup=false) {
    const char *actual=g.accept(c,"d","b","c",105000,clock,retain,dup);
    return expected ? actual && !strcmp(actual,expected) : actual==nullptr;
  };
  if(!check("REJECTED_CLOCK",false)||!check("REJECTED_RETAINED",true,true)||!check("REJECTED_DUP_FLAG",true,false,true))return false;
  c.device="other";if(!check("REJECTED_TARGET"))return false;c.device="d";
  c.boot="old";if(!check("REJECTED_BOOT"))return false;c.boot="b";
  c.connection="old";if(!check("REJECTED_CONNECTION"))return false;c.connection="c";
  c.action="COOL";if(!check("REJECTED_ACTION"))return false;c.action="OFF";
  c.expires=104000;if(!check("REJECTED_TIME"))return false;c.expires=110000;
  if(!check(nullptr)||!check("REJECTED_DUPLICATE"))return false;
  c.id="22222222-2222-4222-8222-222222222222";g.count=128;
  return check("REJECTED_CAPACITY");
}
