#include "fusion.h"
#include <cstring>
namespace freej_gpu {
ChainPlan::operator bool() const{return std::strcmp(reason,"none")==0;}
ChainResult::operator bool() const{return std::strcmp(reason,"none")==0;}
namespace {
bool valid(const freej_engine::FrameLease &f) {ColorInput input;input.frame=f;return bool(plan_color(input));}
bool compatible(const ChainStep &step) {return step.kind==ChainKind::color && color_run_eligible(step.color.kind);}
}
ChainPlan plan_chain(const ChainInput &input) {
  ChainPlan plan;auto reject=[&](const char *why){plan.reason=why;return plan;};
  if(!valid(input.frame))return reject("chain-frame");
  if(input.steps.empty() || input.steps.size()>64)return reject("chain-limit");
  // Validate every later step before a stateful boundary can execute.
  for(const auto &step:input.steps) {
    if(int(step.kind)<0 || int(step.kind)>int(ChainKind::alpha))return reject("chain-kind");
    if(step.kind==ChainKind::color) {
      if(step.cpu || step.color.frame)return reject("chain-step");
      auto color=step.color;color.frame=input.frame;
      const auto p=plan_color(color);if(!p)return reject(p.reason);
    }else if(!step.cpu || step.color.frame || !step.color.plugin.empty())return reject("chain-boundary");
  }
  for(unsigned first=0;first<input.steps.size();) {
    unsigned count=1;const auto &step=input.steps[first];
    if(compatible(step) && !step.observe)while(count<color_run_limit && first+count<input.steps.size() && compatible(input.steps[first+count])) {
      ++count;if(input.steps[first+count-1].observe)break;
    }
    plan.runs.push_back({first,count,step.kind!=ChainKind::color});first+=count;
  }
  plan.input=input;plan.reason="none";return plan;
}
freej_engine::FrameLease chain_frame(const freej_engine::FrameLease &source,const std::vector<std::uint32_t> &pixels) {
  if(!valid(source) || pixels.size()!=source->pixels.size())return {};
  freej_engine::FrameStore store;auto frame=store.prepare(pixels.data(),source->layout);
  if(!frame)return {};
  store.publish(frame);frame->timestamp=source->timestamp;return store.acquire();
}
ChainResult evaluate_chain(const ChainInput &input,const ColorRunEvaluator &evaluate) {
  ChainResult result;const auto plan=plan_chain(input);
  if(!plan){result.reason=plan.reason;return result;}
  if(!evaluate){result.reason="chain-evaluator";return result;}
  auto current=input.frame;
  for(const auto &run:plan.runs) {
    const auto &last=plan.input.steps[run.first+run.count-1];freej_engine::FrameLease next;
    if(run.cpu) {
      ++result.cpu_calls;next=input.steps[run.first].cpu(current);
    }else {
      std::vector<ColorInput> colors;
      for(unsigned i=0;i<run.count;++i){auto color=plan.input.steps[run.first+i].color;color.frame={};colors.push_back(std::move(color));}
      next=evaluate(current,colors,plan.input.fuse);
    }
    if(!valid(next) || next->layout.width!=current->layout.width || next->layout.height!=current->layout.height || next->timestamp!=current->timestamp) {
      result.reason="chain-output";return result;
    }
    // A boundary may return borrowed/relabelled content. Copy publication here
    // gives the next GPU consumer an independently owned, collision-free key.
    current=chain_frame(next,next->pixels);
    if(!current){result.reason="chain-output";return result;}
    if(last.observe)result.observed.emplace_back(run.first+run.count-1,current);
  }
  result.frame=current;result.reason="none";return result;
}
ChainResult chain_scalar(const ChainInput &input) {
  return evaluate_chain(input,[](auto frame,const auto &colors,bool) {
    for(auto color:colors){color.frame=frame;frame=chain_frame(frame,color_scalar(plan_color(color)));if(!frame)break;}
    return frame;
  });
}
}
