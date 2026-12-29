#include "color.h"
#include "../engine/portable_operations.h"
#include <algorithm>
#include <cstring>

namespace freej_gpu {
ColorPlan::operator bool() const { return std::strcmp(reason,"none")==0; }
ColorPlan plan_color(const ColorInput &input) {
  ColorPlan plan;
  auto reject=[&](const char *why){plan.reason=why;return plan;};
  if(!input.plugin.empty())return reject("unsupported-effect-plugin");
  if(int(input.kind)<0 || int(input.kind)>int(Color::chroma_key))return reject("color-kind");
  const auto &f=input.frame;
  if(!f || !freej_ops::packed_extent(f->layout.width,f->layout.height) ||
     f->layout.stride_bytes!=std::size_t(f->layout.width)*4 || f->layout.format!=freej_engine::FrameFormat::rgba32 ||
     f->pixels.size()!=std::size_t(f->layout.width)*f->layout.height || !f->generation || !f->source_incarnation)
    return reject("color-frame");
  const auto operation=freej_ops::Operation(int(freej_ops::Operation::brightness)+int(input.kind));
  if(!freej_ops::color_controls(operation,input.amount,input.key,input.threshold,input.softness,plan.uniform))
    return reject("color-parameter");
  plan.width=f->layout.width;plan.height=f->layout.height;plan.input=input;plan.reason="none";return plan;
}
std::vector<std::uint32_t> color_scalar(const ColorPlan &plan) {
  if(!plan)return {};
  const auto verified=plan_color(plan.input);
  if(!verified || verified.width!=plan.width || verified.height!=plan.height || verified.uniform!=plan.uniform)return {};
  auto result=plan.input.frame->pixels;
  for(auto &word:result) word=freej_ops::color_pixel(word,plan.uniform);
  return result;
}
}
