#include <moppe/terrain/river.hh>
#include <cstdio>
using namespace moppe;
using namespace moppe::terrain;
int main() {
  float threshold=visible_river_minimum_area().numerical_value_in(u::m2);
  std::fwrite(&threshold,sizeof(float),1,stdout);
  auto probe=[](float a){
    auto area=a*u::m2;
    float out[]={river_discharge(area).numerical_value_in(u::m2*u::m/u::s),river_width(area).numerical_value_in(u::m),river_depth(area).numerical_value_in(u::m)};
    std::fwrite(out,sizeof(float),3,stdout);
  };
  for(float a:{-1.f,0.f,threshold,1.e6f,13.e6f,24999998.f,25.e6f,25000002.f,50.e6f,1.e9f,1.2e9f}) probe(a);
  for(int i=1;i<=10000;++i) probe(float(i)*i*13.1f);
}
