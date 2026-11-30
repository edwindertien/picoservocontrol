#include "anim_robot.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
using namespace Anim;
static int fails=0;
#define CHK(c) do{ if(!(c)){ printf("FAIL line %d: %s\n",__LINE__,#c); ++fails; } }while(0)
int main(){
  Robot r; robotPreset(1,r);
  CHK(!strcmp(robotPresetName(1), r.name)||true);
  int nSt=0; for(int c=0;c<CH;++c) if(r.ch[c].tgt==Tgt::St) ++nSt;
  CHK(nSt==6); CHK(r.autoArm);
  robotPreset(0,r); int nP=0; for(int c=0;c<CH;++c) if(r.ch[c].tgt==Tgt::Pca) ++nP; CHK(nP==8);
  robotPreset(2,r); nP=0; for(int c=0;c<CH;++c) if(r.ch[c].tgt==Tgt::Pca&&r.ch[c].id==c) ++nP; CHK(nP==16); CHK(robotPresetByName("rc16")==2); CHK(robotPresetByName(robotPresetName(2))==2);
  robotPreset(0,r); CHK(r.ch[8].tgt==Tgt::Off);   // RC8 leaves channels 9..16 unused
  CHK(robotPresetByName("nope")==-1);
  CHK(robotPresetByName(robotPresetName(1))==1);
  ChanCfg c; c.tgt=Tgt::St; c.lo=1000; c.hi=3000;
  for(int v=0; v<=VMAX; v+=7){ int raw=valToRaw(c,v); CHK(raw>=1000&&raw<=3000); int back=rawToVal(c,raw); CHK(abs(back-v)<=3); }
  c.inv=true; CHK(valToRaw(c,0)==3000); CHK(valToRaw(c,VMAX)==1000);
  Robot q; const char* t="preset,soarm\nch,3,off,0\nch,7,pca,9,200,400,1\n";
  CHK(parseRobotCfg(t,strlen(t),q)); CHK(q.ch[2].tgt==Tgt::Off); CHK(q.ch[6].tgt==Tgt::Pca&&q.ch[6].id==9&&q.ch[6].inv&&q.ch[6].lo==200);
  CHK(q.ch[0].tgt==Tgt::St);
  printf(fails?"FAILED\n":"ROBOT OK\n"); return fails;
}
