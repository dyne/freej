#pragma once

#include <algorithm>
#include <cstdint>
#include <string_view>

namespace freej_ops {

// These IDs match the four LINEAR operations admitted by placement.frag.
enum class LinearBlend : std::uint32_t { none = 0, add = 3, subtract = 4, difference = 6, multiply = 7 };

inline constexpr LinearBlend linear_blend_mode(std::string_view name) {
  if (name == "add") return LinearBlend::add;
  if (name == "subtract") return LinearBlend::subtract;
  if (name == "difference") return LinearBlend::difference;
  if (name == "multiply") return LinearBlend::multiply;
  return LinearBlend::none;
}

inline constexpr std::uint32_t linear_blend(LinearBlend mode, std::uint32_t source,
                                            std::uint32_t destination, std::uint8_t opacity) {
  std::uint32_t output = 0;
  for (unsigned shift = 0; shift < 32; shift += 8) {
    const unsigned s = source >> shift & 255, d = destination >> shift & 255;
    unsigned after = d;
    switch (mode) {
      case LinearBlend::add: after = std::min(s + d, 255u); break;
      case LinearBlend::subtract: after = s > d ? s - d : 0; break;
      case LinearBlend::difference: after = s > d ? s - d : d - s; break;
      case LinearBlend::multiply: after = std::min(s * d, 255u); break;
      case LinearBlend::none: break;
    }
    // Historical LINEAR acts on alpha like any other byte. Opacity fades the
    // result back toward the destination after the operation saturates.
    output |= ((after * opacity + d * (255 - opacity) + 127) / 255) << shift;
  }
  return output;
}

} // namespace freej_ops
