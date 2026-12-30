#include "spatial.h"
#include <cstring>
namespace freej_gpu {
SpatialPlan::operator bool() const {return std::strcmp(reason,"none")==0;}
SpatialPlan plan_spatial(const SpatialInput &input) {
  SpatialPlan plan;auto reject=[&](const char *why){plan.reason=why;return plan;};
  if(!input.plugin.empty())return reject("unsupported-effect-plugin");
  if(input.radius>=freej_ops::gaussian_weights.size())return reject("spatial-radius");
  if(input.filter!=freej_ops::Operation{} && (!freej_ops::exact_filter(input.filter) ||
     input.radius || input.generates() || input.convolution || input.glow))
    return reject("spatial-filter");
  if(input.convolution && (input.radius || input.generates() || !freej_ops::valid_convolution(*input.convolution)))
    return reject("spatial-convolution");
  if(input.glow && (input.radius || input.convolution || input.generates() || !freej_ops::valid_glow(*input.glow)))
    return reject("spatial-glow");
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
  plan.weights=freej_ops::gaussian_weights[input.glow && input.glow->gain?input.glow->radius:input.radius];
  plan.width=w;plan.height=h;
  plan.input=input;plan.reason="none";return plan;
}
std::vector<std::uint32_t> spatial_scalar(const SpatialPlan &plan) {
  if(!plan)return {};
  const auto verified=plan_spatial(plan.input);
  if(!verified || verified.width!=plan.width || verified.height!=plan.height || verified.phase!=plan.phase || verified.weights!=plan.weights)return {};
  if(plan.input.glow) {
    const auto &source=plan.input.frame->pixels;
    if(!plan.input.glow->gain)return source;
    std::vector<std::uint32_t> target(source.size()),scratch(source.size());
    freej_ops::glow_pixels(source.data(),scratch.data(),target.data(),plan.width,plan.height,*plan.input.glow);
    return target;
  }
  std::vector<std::uint32_t> pixels;
  if(plan.input.generates()) {
    const freej_ops::Generator generator{plan.input.source, plan.input.value, plan.phase};
    pixels.resize(std::size_t(plan.width)*plan.height);
    for(unsigned y=0;y<plan.height;++y)for(unsigned x=0;x<plan.width;++x)
      pixels[std::size_t(y)*plan.width+x]=generator.pixel(x,y);
  } else if(plan.input.filter!=freej_ops::Operation{}) {
    pixels.resize(plan.input.frame->pixels.size());
    freej_ops::exact_filter_pixels(plan.input.filter,plan.input.frame->pixels.data(),pixels.data(),plan.width,plan.height);
    return pixels;
  } else if(plan.input.convolution) {
    pixels.resize(plan.input.frame->pixels.size());
    freej_ops::convolve(plan.input.frame->pixels.data(), pixels.data(), plan.width, plan.height, *plan.input.convolution);
    return pixels;
  } else pixels=plan.input.frame->pixels;
  if(!plan.input.radius)return pixels;
  std::vector<std::uint32_t> scratch(pixels.size());
  // Quantize after each axis. Clamp coordinates, and filter straight RGBA
  // channels independently, including hidden RGB; do not extend with zero alpha.
  freej_ops::gaussian_axis(pixels.data(), scratch.data(), plan.width, plan.height, plan.input.radius, false);
  freej_ops::gaussian_axis(scratch.data(), pixels.data(), plan.width, plan.height, plan.input.radius, true);
  return pixels;
}
}
