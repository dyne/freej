#include "transition.h"
#include <cstring>
#include <algorithm>
namespace freej_gpu {
TransitionPlan::operator bool() const {return std::strcmp(reason,"none")==0;}
namespace {
bool valid(const freej_engine::FrameLease &f) {
  return f && f->layout.width && f->layout.height && f->layout.width<=8192 && f->layout.height<=8192 &&
    std::uint64_t(f->layout.width)*f->layout.height*4<=64*1024*1024 &&
    f->layout.stride_bytes==std::size_t(f->layout.width)*4 && f->layout.format==freej_engine::FrameFormat::rgba32 &&
    f->pixels.size()==std::size_t(f->layout.width)*f->layout.height && f->generation && f->source_incarnation;
}
}
TransitionPlan plan_transition(const TransitionInput &input) {
  TransitionPlan plan;
  const auto reject=[&](const char *why){plan.reason=why;return plan;};
  if(!input.plugin.empty())return reject("unsupported-mixer-plugin");
  if(int(input.kind)<0 || int(input.kind)>int(Transition::luma_matte))return reject("transition-kind");
  if(!valid(input.first))return reject("transition-first");
  if(!valid(input.second))return reject("transition-second");
  if(input.kind!=Transition::luma_matte && input.matte)return reject("transition-arity");
  if(input.kind==Transition::luma_matte && !valid(input.matte))return reject("transition-matte");
  const auto &a=input.first->layout;
  const auto same=[&](const auto &f){return f->layout.width==a.width && f->layout.height==a.height;};
  if(!same(input.second) || (input.kind==Transition::luma_matte && !same(input.matte)))return reject("transition-extents");
  if(input.clock.count()<0 || input.start.count()<0 || input.duration.count()<=0)return reject("transition-clock");
  plan.width=a.width;plan.height=a.height;
  if(input.clock>input.start) {
    auto remainder=std::uint64_t(input.clock.count()-input.start.count());
    const auto duration=std::uint64_t(input.duration.count());
    if(remainder>=duration)plan.progress=65536;
    else for(unsigned bit=0;bit<16;++bit) {
      remainder*=2;plan.progress*=2;
      if(remainder>=duration){remainder-=duration;++plan.progress;}
    }
  }
  plan.input=input;plan.reason="none";return plan;
}
std::vector<std::uint32_t> transition_scalar(const TransitionPlan &plan) {
  if(!plan)return {};
  const auto verified=plan_transition(plan.input);
  if(!verified || verified.width!=plan.width || verified.height!=plan.height || verified.progress!=plan.progress)return {};
  const auto &a=plan.input.first->pixels,&b=plan.input.second->pixels;
  if(!plan.progress)return a;
  if(plan.progress==65536)return b;
  std::vector<std::uint32_t> result(a.size());
  for(unsigned y=0;y<plan.height;++y)for(unsigned x=0;x<plan.width;++x) {
    auto i=std::size_t(y)*plan.width+x;
    if(plan.input.kind==Transition::crossfade) {
      for(unsigned shift:{0,8,16,24}) {
        const auto first=(a[i]>>shift)&255,second=(b[i]>>shift)&255;
        result[i]|=((first*(65536-plan.progress)+second*plan.progress+32768)>>16)<<shift;
      }
    } else {
      bool second=false;
      if(plan.input.kind==Transition::luma_matte) {
        const auto word=plan.input.matte->pixels[i];
        const auto luma=(77*((word>>16)&255)+150*((word>>8)&255)+29*(word&255)+128)>>8;
        second=luma*256<=plan.progress;
      } else {
        const bool horizontal=plan.input.kind==Transition::wipe_left || plan.input.kind==Transition::wipe_right;
        auto extent=horizontal?plan.width:plan.height,coordinate=horizontal?x:y;
        if(plan.input.kind==Transition::wipe_right || plan.input.kind==Transition::wipe_down)coordinate=extent-1-coordinate;
        second=coordinate*65536<plan.progress*extent;
      }
      result[i]=second?b[i]:a[i];
    }
  }return result;
}
}
