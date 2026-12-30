#pragma once
// Private CPU execution adapter. Native IDs never enter the frei0r inventory.
#include "editor/json.h"
#include "engine/portable_operations.h"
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
  if(const auto *info=freej_ops::describe(freej_ops::version,freej_ops::native_operation(id)))return info->arity;
  invalid("unknown native operation: "+id);
}
inline double number(const Json &v,const std::string &key,double lo,double hi,bool integer=false) {
  double n;
  if(auto *p=std::get_if<double>(&v.value))n=*p;
  else if(auto *p=std::get_if<std::int64_t>(&v.value))n=double(*p);
  else invalid("native parameter "+key+" must be a number");
  if(!freej_ops::in_range(n,lo,hi) || (integer && std::floor(n)!=n))
    invalid("native parameter "+key+" is out of range");
  return n;
}
inline freej_ops::Convolution convolution_parameters(const Json::Object &object) {
  freej_ops::Convolution kernel;
  for(const auto &[key,value]:object) {
    if(key=="preset") {
      const auto *name=std::get_if<std::string>(&value.value);
      if(object.size()!=1 || !name || !freej_ops::convolution_preset(*name,kernel))
        invalid("invalid native convolution preset");
    } else if(key=="weights") {
      const auto *weights=std::get_if<Json::Array>(&value.value);
      if(!weights || weights->size()!=kernel.weights.size())invalid("convolution weights require nine Q8 integers");
      for(unsigned i=0;i<weights->size();++i)
        kernel.weights[i]=std::int32_t(number((*weights)[i],key,INT16_MIN,INT16_MAX,true));
    } else if(key=="bias")kernel.bias=std::int32_t(number(value,key,INT32_MIN,INT32_MAX,true));
    else invalid("unknown native parameter: "+key);
  }
  if(!freej_ops::valid_convolution(kernel))invalid("native convolution accumulator exceeds signed 32-bit bounds");
  return kernel;
}
inline Json parameters(const std::string &id,const Json &raw) {
  const auto count=arity(id);
  auto *object=std::get_if<Json::Object>(&raw.value);
  if(!object)invalid("native parameters must be an object");
  if(id=="native:convolution3x3") {
    convolution_parameters(*object);
    return raw;
  }
  if(freej_ops::exact_filter(freej_ops::native_operation(id))) {
    if(!object->empty())invalid("native filter takes no parameters");
    return raw;
  }
  if(!count && !raw.has("width"))invalid("native source requires width");
  if(!count && !raw.has("height"))invalid("native source requires height");
  if(id=="native:solid" && !raw.has("color"))invalid("native solid requires color");
  Json::Object defaults;
  if(id=="native:solid")defaults={{"width",nullptr},{"height",nullptr},{"color",nullptr}};
  else if(!count)defaults={{"width",nullptr},{"height",nullptr},{"seed",std::int64_t(0xff000000)}};
  else if(count>1)defaults={{"progress",0.0}};
  else if(id=="native:gaussian-blur")defaults={{"radius",0}};
  else if(id=="native:glow") {
    const freej_ops::Glow glow;
    defaults={{"radius",int(glow.radius)},{"threshold",int(glow.threshold)},{"spread",int(glow.spread)},
              {"gain",int(glow.gain)},{"color",int(glow.color)}};
  }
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
    } else if(id=="native:glow")
      number(value,key,0,key=="radius"?8:key=="color"?0xffffff:255,true);
    else if(key=="width" || key=="height")number(value,key,1,8192,true);
    else if(key=="seed" || key=="color")number(value,key,0,4294967295.0,true);
    else if(key=="radius")number(value,key,0,8,true);
    else if(key=="amount")number(value,key,id=="native:brightness"?-1:0,id=="native:brightness"?1:2);
    else number(value,key,0,1);
  }
  if(!count && !freej_ops::packed_extent(unsigned(number(defaults.at("width"),"width",1,8192)),
                                        unsigned(number(defaults.at("height"),"height",1,8192))))
    invalid("native source exceeds 64 MiB");
  return defaults;
}
inline std::chrono::nanoseconds clock(double seconds) {
  std::int64_t tick;
  if(!freej_ops::spatial_nanoseconds(seconds,tick))
    invalid("native clock exceeds nanosecond range");
  return std::chrono::nanoseconds(tick);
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
  const auto operation=freej_ops::native_operation(id);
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
    in.kind=freej_gpu::Transition(int(operation)-int(freej_ops::Operation::crossfade));
    in.first=leases[0];in.second=leases[1];if(count==3)in.matte=leases[2];
    // Q16 progress is the transition twin's stable quantization contract.
    in.duration=std::chrono::nanoseconds(65536);in.clock=std::chrono::nanoseconds(std::int64_t(std::floor(n("progress")*65536)));
    auto plan=freej_gpu::plan_transition(in);if(!plan)invalid(plan.reason);
    return plan;
  } else if(!count || operation==freej_ops::Operation::gaussian_blur ||
            operation==freej_ops::Operation::convolution || operation==freej_ops::Operation::glow ||
            freej_ops::exact_filter(operation)) {
    freej_gpu::SpatialInput in;in.clock=timestamp;
    if(count){
      in.frame=leases[0];
      if(freej_ops::exact_filter(operation))in.filter=operation;
      else if(operation==freej_ops::Operation::convolution)
        in.convolution=convolution_parameters(std::get<Json::Object>(params.value));
      else if(operation==freej_ops::Operation::glow)
        in.glow=freej_ops::Glow{unsigned(n("radius")),unsigned(n("threshold")),unsigned(n("spread")),
                              unsigned(n("gain")),std::uint32_t(n("color"))};
      else in.radius=unsigned(n("radius"));
    }
    else {
      in.source=operation;
      in.width=unsigned(n("width"));in.height=unsigned(n("height"));
      in.value=std::uint32_t(n(operation==freej_ops::Operation::solid?"color":"seed"));
    }
    auto plan=freej_gpu::plan_spatial(in);if(!plan)invalid(plan.reason);
    return plan;
  } else {
    freej_gpu::ColorInput in;in.frame=leases[0];
    in.kind=freej_gpu::Color(int(operation)-int(freej_ops::Operation::brightness));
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
