#pragma once
// Private CPU execution adapter. Native IDs never enter the frei0r inventory.
#include "editor/json.h"
#include "gpu/color.h"
#include "gpu/spatial.h"
#include "gpu/transition.h"
#include <cmath>
#include <algorithm>

namespace { namespace freej_picture {
using freej_edit::Json;
[[noreturn]] inline void invalid(const std::string &text) {
  throw freej_edit::Error("invalid_request","/picture/native",text);
}
inline unsigned arity(const std::string &id) {
  if(id=="native:source")return 0;
  if(id=="native:brightness" || id=="native:contrast" || id=="native:saturation" ||
     id=="native:chroma-key" || id=="native:gaussian-blur")return 1;
  if(id=="native:crossfade" || id=="native:wipe-left" || id=="native:wipe-right" ||
     id=="native:wipe-up" || id=="native:wipe-down")return 2;
  if(id=="native:luma-matte")return 3;
  invalid("unknown native operation: "+id);
}
inline double number(const Json &v,const std::string &key,double lo,double hi,bool integer=false) {
  double n;
  if(auto *p=std::get_if<double>(&v.value))n=*p;
  else if(auto *p=std::get_if<std::int64_t>(&v.value))n=double(*p);
  else invalid("native parameter "+key+" must be a number");
  if(!std::isfinite(n) || n<lo || n>hi || (integer && std::floor(n)!=n))
    invalid("native parameter "+key+" is out of range");
  return n;
}
inline Json parameters(const std::string &id,const Json &raw) {
  const auto count=arity(id);
  auto *object=std::get_if<Json::Object>(&raw.value);
  if(!object)invalid("native parameters must be an object");
  if(!count && !raw.has("width"))invalid("native source requires width");
  if(!count && !raw.has("height"))invalid("native source requires height");
  Json::Object defaults;
  if(!count)defaults={{"width",nullptr},{"height",nullptr},{"seed",std::int64_t(0xff000000)}};
  else if(count>1)defaults={{"progress",0.0}};
  else if(id=="native:gaussian-blur")defaults={{"radius",0}};
  else if(id=="native:chroma-key")defaults={{"key",Json::Array{0,1,0}},{"threshold",0.0},{"softness",0.0}};
  else defaults={{"amount",id=="native:brightness"?0.0:1.0}};
  for(const auto &[key,value]:*object) {
    if(!defaults.count(key))invalid("unknown native parameter: "+key);
    defaults[key]=value;
  }
  for(const auto &[key,value]:defaults) {
    if(key=="key") {
      auto *a=std::get_if<Json::Array>(&value.value);
      if(!a || a->size()!=3)invalid("native parameter key requires three RGB numbers");
      for(const auto &c:*a)number(c,key,0,1);
    } else if(key=="width" || key=="height")number(value,key,1,8192,true);
    else if(key=="seed")number(value,key,0,4294967295.0,true);
    else if(key=="radius")number(value,key,0,8,true);
    else if(key=="amount")number(value,key,id=="native:brightness"?-1:0,id=="native:brightness"?1:2);
    else number(value,key,0,1);
  }
  if(!count && number(defaults.at("width"),"width",1,8192)*number(defaults.at("height"),"height",1,8192)*4>64*1024*1024)
    invalid("native source exceeds 64 MiB");
  return defaults;
}
inline std::chrono::nanoseconds clock(double seconds) {
  if(!std::isfinite(seconds) || seconds<0 || seconds>=double(INT64_MAX)/1e9)
    invalid("native clock exceeds nanosecond range");
  return std::chrono::nanoseconds(std::int64_t(seconds*1e9));
}
// CPU plugins retain their original finite double clock contract. Internal
// publication metadata saturates when that clock cannot fit nanoseconds.
inline std::chrono::nanoseconds timestamp(double seconds) {
  if(seconds>=double(INT64_MAX)/1e9)return std::chrono::nanoseconds::max();
  return clock(seconds);
}
using Plan=std::variant<freej_gpu::ColorPlan,freej_gpu::SpatialPlan,freej_gpu::TransitionPlan>;
inline Plan plan(const std::string &id,const Json &params,
    const std::vector<freej_engine::FrameLease> &frames,double seconds) {
  const auto count=arity(id);
  if(count!=frames.size())invalid("native input arity differs");
  const auto timestamp=clock(seconds);
  for(const auto &frame:frames) if(frame->layout.width!=frames[0]->layout.width || frame->layout.height!=frames[0]->layout.height)
    invalid("picture inputs must have identical geometry");
  std::vector<freej_engine::FrameLease> leases;
  // Picture's packed little-endian BGRA is the twins' native ARGB word format.
  for(const auto &frame:frames) {
    if(frame->layout.format==freej_engine::FrameFormat::rgba32 && frame->generation && frame->source_incarnation) {
      leases.push_back(frame);continue;
    }
    auto copy=std::make_shared<freej_engine::Frame>(*frame);
    copy->layout.format=freej_engine::FrameFormat::rgba32;
    copy->generation=1;copy->source_incarnation=1;leases.push_back(copy);
  }
  auto n=[&](const char *key){return number(params.at(key),key,-4294967295.0,4294967295.0);};
  if(count>1) {
    freej_gpu::TransitionInput in;
    in.kind=id=="native:crossfade"?freej_gpu::Transition::crossfade:
      id=="native:wipe-left"?freej_gpu::Transition::wipe_left:id=="native:wipe-right"?freej_gpu::Transition::wipe_right:
      id=="native:wipe-up"?freej_gpu::Transition::wipe_up:id=="native:wipe-down"?freej_gpu::Transition::wipe_down:freej_gpu::Transition::luma_matte;
    in.first=leases[0];in.second=leases[1];if(count==3)in.matte=leases[2];
    // Q16 progress is the transition twin's stable quantization contract.
    in.duration=std::chrono::nanoseconds(65536);in.clock=std::chrono::nanoseconds(std::int64_t(std::floor(n("progress")*65536)));
    auto plan=freej_gpu::plan_transition(in);if(!plan)invalid(plan.reason);
    return plan;
  } else if(!count || id=="native:gaussian-blur") {
    freej_gpu::SpatialInput in;in.generate=!count;in.clock=timestamp;
    if(count){in.frame=leases[0];in.radius=unsigned(n("radius"));}
    else {in.width=unsigned(n("width"));in.height=unsigned(n("height"));in.seed=std::uint32_t(n("seed"));}
    auto plan=freej_gpu::plan_spatial(in);if(!plan)invalid(plan.reason);
    return plan;
  } else {
    freej_gpu::ColorInput in;in.frame=leases[0];
    in.kind=id=="native:brightness"?freej_gpu::Color::brightness:id=="native:contrast"?freej_gpu::Color::contrast:
      id=="native:saturation"?freej_gpu::Color::saturation:freej_gpu::Color::chroma_key;
    if(in.kind==freej_gpu::Color::chroma_key) {
      const auto &rgb=std::get<Json::Array>(params.at("key").value);
      for(unsigned i=0;i<3;++i)in.key[i]=number(rgb[i],"key",0,1);
      in.threshold=n("threshold");in.softness=n("softness");
    } else in.amount=n("amount");
    auto plan=freej_gpu::plan_color(in);if(!plan)invalid(plan.reason);
    return plan;
  }
}
inline std::shared_ptr<freej_engine::Frame> evaluate(const std::string &id,const Json &params,
    const std::vector<freej_engine::FrameLease> &frames,double seconds) {
  const auto prepared=plan(id,params,frames,seconds);
  auto out=std::make_shared<freej_engine::Frame>();
  std::visit([&](const auto &p){
    using P=std::decay_t<decltype(p)>;
    if constexpr(std::is_same_v<P,freej_gpu::ColorPlan>)out->pixels=freej_gpu::color_scalar(p);
    else if constexpr(std::is_same_v<P,freej_gpu::SpatialPlan>)out->pixels=freej_gpu::spatial_scalar(p);
    else out->pixels=freej_gpu::transition_scalar(p);
    out->layout={p.width,p.height,std::size_t(p.width)*4,freej_engine::FrameFormat::bgra32};
  },prepared);
  return out;
}
} }
