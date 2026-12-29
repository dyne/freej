#include "spatial.h"
#include <algorithm>
#include <cstring>
namespace freej_gpu {
SpatialPlan::operator bool() const {return std::strcmp(reason,"none")==0;}
SpatialPlan plan_spatial(const SpatialInput &input) {
  SpatialPlan plan;auto reject=[&](const char *why){plan.reason=why;return plan;};
  if(!input.plugin.empty())return reject("unsupported-effect-plugin");
  if(input.radius>=freej_ops::gaussian_weights.size())return reject("spatial-radius");
  if(input.source != freej_ops::Operation::solid &&
     !freej_ops::spatial_phase(input.clock.count(),plan.phase))return reject("spatial-clock");
  if(input.generates() && (input.frame ||
     (input.source != freej_ops::Operation::checker && input.source != freej_ops::Operation::solid)))
    return reject("spatial-source");
  unsigned w=input.width,h=input.height;
  if(!input.generates()) {
    const auto &f=input.frame;
    if(!f || f->layout.stride_bytes!=std::size_t(f->layout.width)*4 || f->layout.format!=freej_engine::FrameFormat::rgba32 ||
       f->pixels.size()!=std::uint64_t(f->layout.width)*f->layout.height || !f->generation || !f->source_incarnation)return reject("spatial-frame");
    if(w || h)return reject("spatial-source");
    w=f->layout.width;h=f->layout.height;
  }
  if(!freej_ops::packed_extent(w,h))return reject("spatial-extents");
  plan.weights=freej_ops::gaussian_weights[input.radius];
  plan.width=w;plan.height=h;
  plan.input=input;plan.reason="none";return plan;
}
std::vector<std::uint32_t> spatial_scalar(const SpatialPlan &plan) {
  if(!plan)return {};
  const auto verified=plan_spatial(plan.input);
  if(!verified || verified.width!=plan.width || verified.height!=plan.height || verified.phase!=plan.phase || verified.weights!=plan.weights)return {};
  std::vector<std::uint32_t> pixels;
  if(plan.input.generates()) {
    const freej_ops::Generator generator{plan.input.source, plan.input.value, plan.phase};
    pixels.resize(std::size_t(plan.width)*plan.height);
    for(unsigned y=0;y<plan.height;++y)for(unsigned x=0;x<plan.width;++x)
      pixels[std::size_t(y)*plan.width+x]=generator.pixel(x,y);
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
