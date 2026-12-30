#pragma once
#include "color.h"
#include <functional>
namespace freej_gpu {
inline constexpr unsigned color_run_limit=8;
inline bool color_run_eligible(Color kind) {return kind!=Color::chroma_key;}

enum class ChainKind { color,plugin,temporal,branch,spatial,alpha };
struct ChainStep {
  ChainKind kind=ChainKind::color;
  ColorInput color; // frame must be absent; binds the current immutable input.
  std::function<freej_engine::FrameLease(const freej_engine::FrameLease&)> cpu;
  bool observe=false; // This output is observable and ends its fused run.
};
struct ChainInput { freej_engine::FrameLease frame;std::vector<ChainStep> steps;bool fuse=true; };
struct ChainRun { unsigned first=0,count=0;bool cpu=false; };
struct ChainPlan {
  ChainInput input;std::vector<ChainRun> runs;const char *reason="invalid-chain";
  explicit operator bool() const;
};
struct ChainResult {
  freej_engine::FrameLease frame;
  std::vector<std::pair<unsigned,freej_engine::FrameLease>> observed;
  unsigned cpu_calls=0;
  const char *reason="invalid-chain";
  explicit operator bool() const;
};
ChainPlan plan_chain(const ChainInput&);
// Copies into a fresh process-unique immutable publication, preserving timestamp.
freej_engine::FrameLease chain_frame(const freej_engine::FrameLease&,const std::vector<std::uint32_t>&);
using ColorRunEvaluator=std::function<freej_engine::FrameLease(const freej_engine::FrameLease&,const std::vector<ColorInput>&,bool)>;
// Full preflight precedes any evaluator/callback. No fallback/replay on failure.
ChainResult evaluate_chain(const ChainInput&,const ColorRunEvaluator&);
ChainResult chain_scalar(const ChainInput&);
}
