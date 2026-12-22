#include "color.h"
#include <algorithm>
#include <cmath>
#include <cstring>

namespace freej_gpu {
ColorPlan::operator bool() const { return std::strcmp(reason,"none")==0; }
ColorPlan plan_color(const ColorInput &input) {
  ColorPlan plan;
  auto reject=[&](const char *why){plan.reason=why;return plan;};
  if(!input.plugin.empty())return reject("unsupported-effect-plugin");
  if(int(input.kind)<0 || int(input.kind)>int(Color::chroma_key))return reject("color-kind");
  const auto &f=input.frame;
  if(!f || !f->layout.width || !f->layout.height || f->layout.width>8192 || f->layout.height>8192 ||
     std::uint64_t(f->layout.width)*f->layout.height*4>64*1024*1024 ||
     f->layout.stride_bytes!=std::size_t(f->layout.width)*4 || f->layout.format!=freej_engine::FrameFormat::rgba32 ||
     f->pixels.size()!=std::size_t(f->layout.width)*f->layout.height || !f->generation || !f->source_incarnation)
    return reject("color-frame");
  auto range=[](double value,double lo,double hi){return std::isfinite(value) && value>=lo && value<=hi;};
  if(!range(input.amount,input.kind==Color::brightness?-1:0,input.kind==Color::brightness?1:2) ||
     !range(input.threshold,0,1) || !range(input.softness,0,1))return reject("color-parameter");
  for(auto value:input.key)if(!range(value,0,1))return reject("color-parameter");
  auto byte=[](double value){return int(std::floor(value*255+0.5));};
  plan.uniform={int(input.kind),input.kind==Color::brightness?byte(input.amount):int(std::floor(input.amount*256+0.5)),
                byte(input.threshold),byte(input.softness),byte(input.key[0]),byte(input.key[1]),byte(input.key[2]),0};
  plan.width=f->layout.width;plan.height=f->layout.height;plan.input=input;plan.reason="none";return plan;
}
std::vector<std::uint32_t> color_scalar(const ColorPlan &plan) {
  if(!plan)return {};
  const auto verified=plan_color(plan.input);
  if(!verified || verified.width!=plan.width || verified.height!=plan.height || verified.uniform!=plan.uniform)return {};
  auto result=plan.input.frame->pixels;
  // floor((n+128)/256), including negative values; never signed-shift negatives.
  auto rounded=[](int n){n+=128;return n>=0?n/256:-((-n+255)/256);};
  for(auto &word:result) {
    int rgb[]={int((word>>16)&255),int((word>>8)&255),int(word&255)};
    int alpha=word>>24;
    const int amount=plan.uniform[1];
    if(plan.input.kind==Color::chroma_key) {
      int distance=0;
      for(int c=0;c<3;++c)distance=std::max(distance,std::abs(rgb[c]-plan.uniform[4+c]));
      int coverage=distance<=plan.uniform[2]?0:255;
      if(plan.uniform[3] && distance>plan.uniform[2])
        coverage=std::min(255,((distance-plan.uniform[2])*255+plan.uniform[3]/2)/plan.uniform[3]);
      alpha=(alpha*coverage+127)/255;
    } else {
      const int luma=(77*rgb[0]+150*rgb[1]+29*rgb[2]+128)/256;
      for(auto &c:rgb) {
        if(plan.input.kind==Color::brightness)c+=amount;
        else if(plan.input.kind==Color::contrast)c=128+rounded((c-128)*amount);
        else c=luma+rounded((c-luma)*amount);
        c=std::clamp(c,0,255);
      }
    }
    word=(std::uint32_t(alpha)<<24)|(rgb[0]<<16)|(rgb[1]<<8)|rgb[2];
  }return result;
}
}
