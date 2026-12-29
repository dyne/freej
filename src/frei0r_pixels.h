#pragma once

#include <array>
#include <bit>
#include <cstdint>

namespace freej_pixels {
// frei0r color models specify byte order. Preserve green and alpha on either
// host endianness when converting between BGRA8888 and RGBA8888.
constexpr std::uint32_t swap_red_blue(std::uint32_t pixel) {
  const auto bytes = std::bit_cast<std::array<std::uint8_t, 4>>(pixel);
  return std::bit_cast<std::uint32_t>(std::array{bytes[2], bytes[1], bytes[0], bytes[3]});
}
}
