#include "core/skywave.h"
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <cmath>
using namespace ohrp; using namespace ohrp::sky;
int main(){
  std::ifstream in("iri.csv"); std::string line; std::getline(in,line);
  printf("F107,m,ut,lat,lon,iri_foF2,ohrp_foF2,iri_foE,ohrp_foE,iri_hm,ohrp_hm,chi\n");
  while(std::getline(in,line)){
    double F,y,m,d,ut,la,lo,f2,fe,hm; char c;
    std::stringstream ss(line); ss>>F>>c>>y>>c>>m>>c>>d>>c>>ut>>c>>la>>c>>lo>>c>>f2>>c>>fe>>c>>hm;
    IonoInputs ii; ii.tx={la,lo}; ii.az=0; ii.time=fromCivil((int)y,(int)m,(int)d,(int)ut,0,0); ii.sfi=F; ii.kp=2; ii.src=FoF2Source::Model;
    Ionosphere io; io.build(ii); IonoPoint p=io.at(0);
    printf("%g,%g,%g,%g,%g,%.3f,%.3f,%.3f,%.3f,%.1f,%.1f,%.1f\n",F,m,ut,la,lo,f2,p.foF2,fe,p.foE,hm,p.hm,p.chi);
  }
}
