#include "LFMF.h"
#include "core/groundwave.h"
#include <cstdio>
#include <cmath>
int main(){
  struct G{const char*n;double s,e;} gs[]={{"sea",5,70},{"wet",0.01,22},{"medium",0.003,13},{"dry",0.001,7},{"very dry",0.0003,4}};
  double fs[]={0.5,1.0,1.9,3.7,7.15,14.2,28.5};
  double ds[]={10,30,100,300,1000};
  double maxd=0; int n=0; double sum=0;
  printf("ground,f_MHz,d_km,OHRP,LFMF,diff\n");
  for(auto&g:gs) for(double f:fs){ ohrp::gw::PathModel m(f,g.s,g.e); for(double d:ds){
     ITS::Propagation::LFMF::Result r; auto rc=ITS::Propagation::LFMF::LFMF(0,0,f,1000,315,d,g.e,g.s,1,r);
     if(rc!=0){printf("rc %d\n",rc);continue;}
     double o=ohrp::gw::fieldDb(m,d); double df=o-r.E_dBuVm;
     if(r.E_dBuVm>-20){ n++; sum+=std::fabs(df); if(std::fabs(df)>maxd)maxd=std::fabs(df);}
     printf("%s,%g,%g,%.2f,%.2f,%.2f\n",g.n,f,d,o,r.E_dBuVm,df);} }
  printf("# n=%d mean|diff|=%.2f max|diff|=%.2f (cases with field > -20 dBuV/m)\n",n,sum/n,maxd);
}
