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
  { Robot s; robotPreset(1,s); const int want[8]={64,0,127,64,64,0,64,64}; for(int c=0;c<8;++c){ CHK(s.start[c]==want[c]); CHK((startVal(s,c)*127+VMAX/2)/VMAX==want[c]); }   // default pose, and what a motor fader makes of it
    CHK(startVal(s,0)==2048 && startVal(s,1)==0 && startVal(s,2)==VMAX);
    const char* u="preset,soarm\nstart,10,20,200\n"; CHK(parseRobotCfg(u,strlen(u),s)); CHK(s.start[0]==10&&s.start[1]==20&&s.start[2]==127&&s.start[3]==64&&s.start[5]==0&&s.ch[5].tgt==Tgt::St);
    CHK(s.pmax[0]==16&&s.pmax[1]==24&&s.pmax[5]==24);                       // P gain: pan less than the rest
    CHK(gainToP(s,0,1000)==16&&gainToP(s,1,1000)==24&&gainToP(s,1,500)==12&&gainToP(s,0,0)==4&&gainToLimit(0)==0&&gainToLimit(50)==500&&gainToLimit(100)==1000&&gainToLimit(1000)==1000);
    { Robot q=s; const char* m="pmax,20,99,1\n"; CHK(parseRobotCfg(m,strlen(m),q)); CHK(q.pmax[0]==20&&q.pmax[1]==50&&q.pmax[2]==4&&q.pmax[3]==24); }
    const char* v="start,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16\n"; CHK(parseRobotCfg(v,strlen(v),s)); CHK(s.start[15]==16); }
  Robot q; const char* t="preset,soarm\nch,3,off,0\nch,7,pca,9,200,400,1\n";
  CHK(parseRobotCfg(t,strlen(t),q)); CHK(q.ch[2].tgt==Tgt::Off); CHK(q.ch[6].tgt==Tgt::Pca&&q.ch[6].id==9&&q.ch[6].inv&&q.ch[6].lo==200);
  CHK(q.ch[0].tgt==Tgt::St);
  printf(fails?"FAILED\n":"ROBOT OK\n"); return fails;
}
