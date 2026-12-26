#include "spatial.h"
#include <algorithm>
#include <cstring>
namespace freej_gpu {
SpatialPlan::operator bool() const {return std::strcmp(reason,"none")==0;}
SpatialPlan plan_spatial(const SpatialInput &input) {
  SpatialPlan plan;auto reject=[&](const char *why){plan.reason=why;return plan;};
  if(!input.plugin.empty())return reject("unsupported-effect-plugin");
  if(input.radius>8)return reject("spatial-radius");
  if(input.clock.count()<0)return reject("spatial-clock");
  if(input.generate && input.frame)return reject("spatial-source");
  unsigned w=input.width,h=input.height;
  if(!input.generate) {
    const auto &f=input.frame;
    if(!f || f->layout.stride_bytes!=std::size_t(f->layout.width)*4 || f->layout.format!=freej_engine::FrameFormat::rgba32 ||
       f->pixels.size()!=std::uint64_t(f->layout.width)*f->layout.height || !f->generation || !f->source_incarnation)return reject("spatial-frame");
    if(w || h)return reject("spatial-source");
    w=f->layout.width;h=f->layout.height;
  }
  if(!w || !h || w>8192 || h>8192 || std::uint64_t(w)*h*4>64*1024*1024)return reject("spatial-extents");
  static constexpr int weights[9][9]={
    {16384,0,0,0,0,0,0,0,0}, {12894,1745,0,0,0,0,0,0,0}, {6596,4001,893,0,0,0,0,0,0},
    {4436,3551,1823,600,0,0,0,0,0}, {3344,2952,2029,1086,453,0,0,0,0},
    {2684,2480,1951,1308,747,364,0,0,0}, {2242,2124,1798,1362,923,560,304,0,0},
    {1926,1851,1638,1336,1004,695,444,261,0}, {1690,1638,1491,1276,1025,774,549,365,229}
  };
  std::copy(std::begin(weights[input.radius]),std::end(weights[input.radius]),plan.weights.begin());
  plan.width=w;plan.height=h;plan.phase=unsigned(input.clock.count()/1000000%256);
  plan.input=input;plan.reason="none";return plan;
}
std::vector<std::uint32_t> spatial_scalar(const SpatialPlan &plan) {
  if(!plan)return {};
  const auto verified=plan_spatial(plan.input);
  if(!verified || verified.width!=plan.width || verified.height!=plan.height || verified.phase!=plan.phase || verified.weights!=plan.weights)return {};
  std::vector<std::uint32_t> pixels;
  if(plan.input.generate) {
    pixels.resize(std::size_t(plan.width)*plan.height);
    const auto seed=plan.input.seed;
    for(unsigned y=0;y<plan.height;++y)for(unsigned x=0;x<plan.width;++x) {
      const auto r=(x+plan.phase+(seed&255))&255,g=(y+plan.phase+((seed>>8)&255))&255;
      const auto b=((x/8+y/8+plan.phase+((seed>>16)&255))&1)*255,a=seed>>24;
      pixels[std::size_t(y)*plan.width+x]=(a<<24)|(r<<16)|(g<<8)|b;
    }
  } else pixels=plan.input.frame->pixels;
  if(!plan.input.radius)return pixels;
  std::vector<std::uint32_t> scratch(pixels.size());
  // Quantize after each axis. Clamp coordinates, and filter straight RGBA
  // channels independently, including hidden RGB; do not extend with zero alpha.
  for(bool vertical:{false,true}) {
    for(unsigned y=0;y<plan.height;++y)for(unsigned x=0;x<plan.width;++x) {
      std::uint32_t word=0;
      for(unsigned shift:{0,8,16,24}) {
        int sum=0;
        for(int d=-int(plan.input.radius);d<=int(plan.input.radius);++d) {
          auto sx=vertical?int(x):std::clamp(int(x)+d,0,int(plan.width)-1);
          auto sy=vertical?std::clamp(int(y)+d,0,int(plan.height)-1):int(y);
          sum+=int((pixels[std::size_t(sy)*plan.width+sx]>>shift)&255)*plan.weights[std::abs(d)];
        }
        word|=std::uint32_t((sum+8192)/16384)<<shift;
      }
      scratch[std::size_t(y)*plan.width+x]=word;
    }
    pixels.swap(scratch);
  }return pixels;
}
}
