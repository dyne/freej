#pragma once
#include "engine/frame_storage.h"
#include <array>
#include <string>
#include <vector>

namespace freej_gpu {
enum class Color { brightness, contrast, saturation, chroma_key };
struct ColorInput {
  Color kind=Color::brightness;
  freej_engine::FrameLease frame;
  double amount=0; // brightness [-1,1]; contrast/saturation [0,2], neutral 1.
  std::array<double,3> key{0,1,0}; // encoded RGB [0,1].
  double threshold=0,softness=0; // Chebyshev byte distance, normalized [0,1].
  std::string plugin; // Never interpreted as a native operation.
};
struct ColorPlan {
  ColorInput input;
  unsigned width=0,height=0;
  // Two std140 ivec4s: mode, amount, threshold, softness; key RGB, reserved.
  std::array<int,8> uniform{};
  const char *reason="invalid-color";
  explicit operator bool() const;
};
ColorPlan plan_color(const ColorInput&);
std::vector<std::uint32_t> color_scalar(const ColorPlan&);
}
