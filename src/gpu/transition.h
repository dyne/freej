#pragma once
#include "engine/frame_storage.h"
#include <chrono>
#include <string>
#include <vector>

namespace freej_gpu {
enum class Transition { crossfade, wipe_left, wipe_right, wipe_up, wipe_down, luma_matte };
struct TransitionInput {
  Transition kind=Transition::crossfade;
  freej_engine::FrameLease first,second,matte;
  std::chrono::nanoseconds clock{},start{},duration{1};
  // Plugin identity is never interpreted as a native transition identifier.
  std::string plugin;
};
struct TransitionPlan {
  TransitionInput input;
  unsigned width=0,height=0,progress=0; // Exact floor(elapsed*65536/duration).
  const char *reason="invalid-transition";
  explicit operator bool() const;
};
// CPU-only validation before output/resource allocation; owns input leases.
TransitionPlan plan_transition(const TransitionInput&);
// Independent scalar twin; native ARGB words, straight alpha/hidden RGB.
std::vector<std::uint32_t> transition_scalar(const TransitionPlan&);
}
