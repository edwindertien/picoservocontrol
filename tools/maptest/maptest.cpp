// PC parity harness: maptest map.json schedule.txt frames  -> prints one line per frame: ch1..ch16 values ('-' = unused)
#include "anim/anim_map.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <vector>
#include <string>
using namespace Anim;
static std::string slurp(const char* p){FILE*f=fopen(p,"rb");if(!f){perror(p);exit(2);}std::string s;char b[4096];size_t n;while((n=fread(b,1,sizeof b,f))>0)s.append(b,n);fclose(f);return s;}
int main(int argc,char**argv){
  if(argc<4){fprintf(stderr,"usage\n");return 2;}
  std::string js=slurp(argv[1]);static MapGraph g;char err[64]={0};
  if(!g.load(js.c_str(),js.size(),err,sizeof err)){printf("LOADERR %s\n",err);return 1;}
  struct E{int f;std::string id;float v;};std::vector<E> sch;
  FILE*f=fopen(argv[2],"r");int fr;char id[16];float v;while(f&&fscanf(f,"%d %15s %f",&fr,id,&v)==3)sch.push_back({fr,id,v});if(f)fclose(f);
  int frames=atoi(argv[3]);
  for(int k=0;k<frames;k++){
    for(auto&e:sch)if(e.f==k)g.setInput(e.id.c_str(),e.v);
    g.step(false);g.step(true);
    for(int c=0;c<MapGraph::MAX_CH;c++){if(g.used(c))printf("%.6f ",g.value01(c));else printf("- ");}
    printf("\n");
  }
}
