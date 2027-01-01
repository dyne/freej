#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <limits>
#include <string_view>
#include "../rgba_pixels.h"

namespace freej_ops {

inline constexpr std::uint16_t version = 1;

enum class Operation : std::uint16_t {
  brightness = 1, contrast = 2, saturation = 3, chroma_key = 4,
  crossfade = 5, wipe_left = 6, wipe_right = 7, wipe_up = 8, wipe_down = 9,
  luma_matte = 10, gaussian_blur = 11, checker = 12, straight_over = 13, solid = 14,
  convolution = 15, glow = 16, invert = 17, sobel = 18
};

enum class Quantization { byte_offset, q8_8, byte_distance, q16, q14_per_axis, byte_phase, opacity_alpha, rgba_bytes };
enum class Clock { none, transition_ns, generator_ns };
enum class Extent { match_inputs, explicit_output };
enum class Border { none, clamp, copy };
enum class Alpha { preserve, key, interpolate, select, filter, seed, straight_over };
enum class Observation { none, output };
enum class Seed { none, checker_xy_parity_alpha };

struct OperationInfo {
  std::string_view native_name;
  unsigned arity;
  Quantization quantization;
  Clock clock;
  Extent extent;
  Border border;
  Alpha alpha;
  Seed seed = Seed::none;
  bool pure = true;
};

namespace detail {
inline constexpr auto match = Extent::match_inputs;
inline constexpr auto none = Border::none;
inline constexpr auto untimed = Clock::none;
inline constexpr auto transition = Clock::transition_ns;
inline constexpr auto keep = Alpha::preserve;
inline constexpr auto select = Alpha::select;
inline constexpr OperationInfo operations[] = {
  {"native:brightness", 1, Quantization::byte_offset, untimed, match, none, keep},
  {"native:contrast", 1, Quantization::q8_8, untimed, match, none, keep},
  {"native:saturation", 1, Quantization::q8_8, untimed, match, none, keep},
  {"native:chroma-key", 1, Quantization::byte_distance, untimed, match, none, Alpha::key},
  {"native:crossfade", 2, Quantization::q16, transition, match, none, Alpha::interpolate},
  {"native:wipe-left", 2, Quantization::q16, transition, match, none, select},
  {"native:wipe-right", 2, Quantization::q16, transition, match, none, select},
  {"native:wipe-up", 2, Quantization::q16, transition, match, none, select},
  {"native:wipe-down", 2, Quantization::q16, transition, match, none, select},
  {"native:luma-matte", 3, Quantization::q16, transition, match, none, select},
  {"native:gaussian-blur", 1, Quantization::q14_per_axis, untimed, match, Border::clamp, Alpha::filter},
  {"native:source", 0, Quantization::byte_phase, Clock::generator_ns, Extent::explicit_output, none, Alpha::seed,
   Seed::checker_xy_parity_alpha},
  {{}, 2, Quantization::opacity_alpha, untimed, match, none, Alpha::straight_over},
  {"native:solid", 0, Quantization::rgba_bytes, untimed, Extent::explicit_output, none, keep},
  {"native:convolution3x3", 1, Quantization::q8_8, untimed, match, Border::clamp, keep},
  {"native:glow", 1, Quantization::q14_per_axis, untimed, match, Border::clamp, Alpha::straight_over},
  {"native:invert", 1, Quantization::rgba_bytes, untimed, match, none, keep},
  {"native:sobel", 1, Quantization::rgba_bytes, untimed, match, Border::copy, keep}
};
}

// Each listed kernel is pure at the declared clock and seed. Observations
// belong to its use in a graph; untrusted plugin names never resolve here.
inline constexpr const OperationInfo *describe(std::uint16_t contract_version, Operation operation) {
  const auto id = static_cast<unsigned>(operation);
  if (contract_version != version || !id || id > std::size(detail::operations)) return nullptr;
  return &detail::operations[id - 1];
}

inline constexpr bool permits(std::uint16_t contract_version, Operation operation,
                              unsigned arity, std::string_view plugin = {}) {
  const auto *info = describe(contract_version, operation);
  return info && info->arity == arity && plugin.empty();
}

inline constexpr Operation native_operation(std::string_view name) {
  if (!name.empty()) {
    for (unsigned i = 0; i < std::size(detail::operations); ++i)
      if (detail::operations[i].native_name == name) return Operation(i + 1);
  }
  return Operation{};
}

enum class PixelEncoding { native_argb_word = 0, rgba_bytes = 1, bgra_bytes = 2, argb_bytes = 3 };

inline constexpr bool exact_filter(Operation operation) {
  return operation == Operation::invert || operation == Operation::sobel;
}

// Each lane is independent, including hidden RGB. In Sobel the original
// alpha and the complete unfiltered outer ring pass through verbatim.
inline void exact_filter_pixels(Operation operation, const std::uint32_t *source,
                                std::uint32_t *target, unsigned width, unsigned height) {
  const auto count = std::size_t(width) * height;
  if (operation == Operation::invert) {
    std::transform(source, source + count, target, [](auto pixel) { return pixel ^ 0x00ffffffu; });
    return;
  }
  std::copy_n(source, count, target);
  for (unsigned y = 1; y + 1 < height; ++y) {
    for (unsigned x = 1; x + 1 < width; ++x) {
      const auto at = std::size_t(y) * width + x;
      auto word = source[at] & 0xff000000u;
      for (unsigned shift : {0u, 8u, 16u}) {
        const auto channel = [shift](std::uint32_t pixel) { return int(pixel >> shift & 255); };
        const auto *top = source + at - width, *center = source + at, *bottom = source + at + width;
        const int tl = channel(top[-1]), tr = channel(top[1]);
        const int bl = channel(bottom[-1]), br = channel(bottom[1]);
        const int gx = tr + 2 * channel(center[1]) + br - tl - 2 * channel(center[-1]) - bl;
        const int gy = tl + 2 * channel(top[0]) + tr - bl - 2 * channel(bottom[0]) - br;
        word |= std::uint32_t(std::min(255, std::abs(gx) + std::abs(gy))) << shift;
      }
      target[at] = word;
    }
  }
}

struct PixelStorage {
  std::size_t size, first_row;
  std::int64_t stride;
  PixelEncoding encoding;
};

using freej_pixels::image_bytes;

inline constexpr bool packed_extent(unsigned width, unsigned height) {
  std::uint64_t bytes = 0;
  return width <= 8192 && height <= 8192 && image_bytes(width, height, 64 * 1024 * 1024, bytes);
}

// The storage starts at byte 0; first_row locates the logical top row.
// Check both endpoint rows before anybody can borrow or copy the storage.
inline constexpr const char *check_rows(std::size_t row_bytes, unsigned height, std::size_t layout_pitch,
                                       PixelStorage storage, std::size_t &pitch) {
  const auto stride = storage.stride;
  const auto magnitude = stride < 0 ? std::uint64_t(-(stride + 1)) + 1 : std::uint64_t(stride);
  constexpr auto max = std::numeric_limits<std::size_t>::max();
  if (magnitude > max) return "row-overflow";
  if (!row_bytes || !height || magnitude < row_bytes || magnitude != layout_pitch) return "invalid-stride";
  if (height - 1 > max / magnitude) return "row-overflow";
  const auto delta = std::size_t(height - 1) * std::size_t(magnitude);
  auto upper = storage.first_row;
  if (stride < 0) {
    if (upper < delta) return "row-bounds";
  } else {
    if (upper > max - delta) return "row-overflow";
    upper += delta;
  }
  if (upper > storage.size || row_bytes > storage.size - upper) return "row-bounds";
  pitch = std::size_t(magnitude);
  return nullptr;
}

inline constexpr bool in_range(double value, double lower, double upper) {
  return value >= lower && value <= upper; // Both comparisons also reject nonfinite controls.
}

inline constexpr bool unit(double value) { return in_range(value, 0, 1); }

inline bool color_controls(Operation operation, double amount, const std::array<double, 3> &key,
                           double threshold, double softness, std::array<int, 8> &uniform) {
  const int mode = int(operation) - int(Operation::brightness);
  if (mode < 0 || mode > int(Operation::chroma_key) - int(Operation::brightness)) return false;
  const bool brightness = operation == Operation::brightness;
  if (!in_range(amount, brightness ? -1 : 0, brightness ? 1 : 2) ||
      !unit(threshold) || !unit(softness) || !unit(key[0]) || !unit(key[1]) || !unit(key[2]))
    return false;
  const auto byte = [](double value) { return int(std::floor(value * 255 + 0.5)); };
  uniform = {mode, brightness ? byte(amount) : int(std::floor(amount * 256 + 0.5)),
             byte(threshold), byte(softness), byte(key[0]), byte(key[1]), byte(key[2]), 0};
  return true;
}

// Evaluate one straight ARGB word using the controls produced by color_controls.
inline std::uint32_t color_pixel(std::uint32_t word, const std::array<int, 8> &uniform) {
  const auto operation = Operation(int(Operation::brightness) + uniform[0]);
  int rgb[] = {int((word >> 16) & 255), int((word >> 8) & 255), int(word & 255)};
  int alpha = word >> 24;
  if (operation == Operation::chroma_key) {
    int distance = 0;
    for (unsigned c = 0; c < 3; ++c)
      distance = std::max(distance, std::abs(rgb[c] - uniform[4+c]));
    const int threshold = uniform[2], softness = uniform[3];
    int coverage = distance <= threshold ? 0 : 255;
    if (softness && distance > threshold)
      coverage = std::min(255, ((distance - threshold) * 255 + softness / 2) / softness);
    alpha = (alpha * coverage + 127) / 255;
  } else {
    // floor((n + 128) / 256) with defined behavior for negative values.
    const auto rounded = [](int n) {
      n += 128;
      return n >= 0 ? n / 256 : -((-n + 255) / 256);
    };
    const int luma = (77 * rgb[0] + 150 * rgb[1] + 29 * rgb[2] + 128) / 256;
    const int amount = uniform[1];
    for (auto &c : rgb) {
      if (operation == Operation::brightness) c += amount;
      else if (operation == Operation::contrast) c = 128 + rounded((c - 128) * amount);
      else c = luma + rounded((c - luma) * amount);
      c = std::clamp(c, 0, 255);
    }
  }
  return (std::uint32_t(alpha) << 24) | (rgb[0] << 16) | (rgb[1] << 8) | rgb[2];
}

inline constexpr unsigned transition_end = 65536;

// Browser timeline values are binary64 seconds. Round each absolute time or
// duration to the nearest signed nanosecond, with positive half ties upward.
// The exclusive upper bound is exactly representable in binary64.
inline bool transition_nanoseconds(double seconds, std::int64_t &tick) {
  if (!(seconds >= 0)) return false;
  const double rounded = std::round(seconds * 1e9);
  if (!(rounded < 0x1p63)) return false;
  tick = std::int64_t(rounded);
  return true;
}

inline constexpr bool transition_progress(std::int64_t clock, std::int64_t start, std::int64_t duration,
                                          unsigned &progress) {
  if (clock < 0 || start < 0 || duration <= 0) return false;
  progress = 0;
  if (clock <= start) return true;
  auto remainder = std::uint64_t(clock - start);
  const auto denominator = std::uint64_t(duration);
  if (remainder >= denominator) {
    progress = transition_end;
    return true;
  }
  // Avoid multiplying a signed 64-bit time interval by 65536.
  for (unsigned bit = 0; bit < 16; ++bit) {
    remainder *= 2;
    progress *= 2;
    if (remainder >= denominator) {
      remainder -= denominator;
      ++progress;
    }
  }
  return true;
}

// Straight native ARGB words. The extents and progress have been validated by
// the caller, including the presence of the matte for luma_matte.
inline constexpr std::uint32_t transition_pixel(Operation operation, unsigned progress,
                                                unsigned width, unsigned height, unsigned x, unsigned y,
                                                std::uint32_t first, std::uint32_t second, std::uint32_t matte) {
  if (!progress) return first;
  if (progress == transition_end) return second;
  if (operation == Operation::crossfade) {
    std::uint32_t result = 0;
    for (unsigned shift : {0, 8, 16, 24}) {
      const auto a = (first >> shift) & 255, b = (second >> shift) & 255;
      result |= ((a * (transition_end - progress) + b * progress + transition_end / 2) >> 16) << shift;
    }
    return result;
  }
  if (operation == Operation::luma_matte) {
    const auto luma = (77 * ((matte >> 16) & 255) + 150 * ((matte >> 8) & 255) + 29 * (matte & 255) + 128) >> 8;
    return luma * 256 <= progress ? second : first;
  }
  const bool horizontal = operation == Operation::wipe_left || operation == Operation::wipe_right;
  const auto extent = horizontal ? width : height;
  auto coordinate = horizontal ? x : y;
  if (operation == Operation::wipe_right || operation == Operation::wipe_down)
    coordinate = extent - 1 - coordinate;
  return coordinate * transition_end < progress * extent ? second : first;
}

inline constexpr bool spatial_phase(std::int64_t clock, unsigned &phase) {
  if (clock < 0) return false;
  phase = unsigned(clock / 1000000 % 256);
  return true;
}

// Match Picture's historical truncation of binary64 seconds before dividing
// by one millisecond. Transition clocks use their own rounding rule.
inline bool spatial_nanoseconds(double seconds, std::int64_t &tick) {
  if (!(seconds >= 0 && seconds < double(INT64_MAX) / 1e9)) return false;
  const double nanoseconds = seconds * 1e9;
  if (!(nanoseconds < 0x1p63)) return false;
  tick = std::int64_t(nanoseconds);
  return true;
}

inline constexpr std::uint32_t checker_pixel(unsigned x, unsigned y, unsigned phase, std::uint32_t seed) {
  const auto r = (x + phase + (seed & 255)) & 255;
  const auto g = (y + phase + ((seed >> 8) & 255)) & 255;
  const auto b = ((x / 8 + y / 8 + phase + ((seed >> 16) & 255)) & 1) * 255;
  return (seed & 0xff000000) | (r << 16) | (g << 8) | b;
}

struct Generator {
  Operation operation;
  std::uint32_t value; // Native checker seed or straight 0xRRGGBBAA.
  unsigned phase = 0;

  constexpr std::uint32_t pixel(unsigned x, unsigned y) const {
    if (operation == Operation::solid) return (value >> 8) | (value << 24);
    return checker_pixel(x, y, phase, value);
  }
};

inline constexpr std::array<std::array<int, 9>, 9> gaussian_weights{{
  {16384,0,0,0,0,0,0,0,0}, {12894,1745,0,0,0,0,0,0,0}, {6596,4001,893,0,0,0,0,0,0},
  {4436,3551,1823,600,0,0,0,0,0}, {3344,2952,2029,1086,453,0,0,0,0},
  {2684,2480,1951,1308,747,364,0,0,0}, {2242,2124,1798,1362,923,560,304,0,0},
  {1926,1851,1638,1336,1004,695,444,261,0}, {1690,1638,1491,1276,1025,774,549,365,229}
}};

template<class Check>
inline void gaussian_axis(const std::uint32_t *source, std::uint32_t *target,
                          int width, int height, unsigned radius, bool vertical, Check check) {
  const auto &weights = gaussian_weights[radius];
  for (int y = 0; y < height; ++y) {
    check();
    for (int x = 0; x < width; ++x) {
      std::array<int, 4> sums{};
      for (int d = -int(radius); d <= int(radius); ++d) {
        const auto sx = vertical ? x : std::clamp(x + d, 0, width - 1);
        const auto sy = vertical ? std::clamp(y + d, 0, height - 1) : y;
        const auto pixel = source[std::size_t(sy) * width + sx];
        const auto weight = weights[d < 0 ? -d : d];
        for (unsigned c = 0; c < sums.size(); ++c)
          sums[c] += int((pixel >> (c * 8)) & 255) * weight;
      }
      std::uint32_t word = 0;
      for (unsigned c = 0; c < sums.size(); ++c)
        word |= std::uint32_t((sums[c] + 8192) / 16384) << (c * 8);
      target[std::size_t(y) * width + x] = word;
    }
  }
}

inline void gaussian_axis(const std::uint32_t *source, std::uint32_t *target,
                          int width, int height, unsigned radius, bool vertical) {
  gaussian_axis(source,target,width,height,radius,vertical,[]{});
}

struct Convolution {
  std::array<std::int32_t, 9> weights{0, 0, 0, 0, 256, 0, 0, 0, 0};
  std::int32_t bias = 0;
};

inline constexpr bool convolution_preset(std::string_view name, Convolution &out) {
  if (name == "sharpen") out = {{0, -256, 0, -256, 1280, -256, 0, -256, 0}, 0};
  else if (name == "edge") out = {{-256, -256, -256, -256, 2048, -256, -256, -256, -256}, 0};
  else return false;
  return true;
}

inline constexpr bool valid_convolution(const Convolution &kernel) {
  auto magnitude = [](std::int64_t value) { return value < 0 ? -value : value; };
  std::int64_t bound = magnitude(kernel.bias) + 128;
  for (auto tap : kernel.weights) {
    if (tap < INT16_MIN || tap > INT16_MAX) return false;
    bound += 255 * magnitude(tap);
  }
  // The triangle inequality covers every partial sum, in either tap order,
  // and leaves room for the half-byte offset before integer division.
  return bound <= INT32_MAX;
}

inline void convolve(const std::uint32_t *source, std::uint32_t *target,
                     int width, int height, const Convolution &kernel) {
  for (int y = 0; y < height; ++y) {
    for (int x = 0; x < width; ++x) {
      std::array<std::int32_t, 3> sums{kernel.bias, kernel.bias, kernel.bias};
      for (int dy = -1; dy <= 1; ++dy) {
        const auto row = std::size_t(std::clamp(y + dy, 0, height - 1)) * width;
        for (int dx = -1; dx <= 1; ++dx) {
          const auto pixel = source[row + std::clamp(x + dx, 0, width - 1)];
          const auto weight = kernel.weights[(dy + 1) * 3 + dx + 1];
          for (unsigned c = 0; c < sums.size(); ++c)
            sums[c] += std::int32_t((pixel >> (c * 8)) & 255) * weight;
        }
      }
      const auto at = std::size_t(y) * width + x;
      auto word = source[at] & 0xff000000u;
      for (unsigned c = 0; c < sums.size(); ++c)
        word |= std::uint32_t(std::min(255, (std::max(0, sums[c]) + 128) / 256)) << (c * 8);
      target[at] = word;
    }
  }
}

struct Glow {
  unsigned radius = 4;
  unsigned threshold = 192;
  unsigned spread = 48;
  unsigned gain = 255;
  std::uint32_t color = 0xffb05b;
};

inline constexpr bool valid_glow(const Glow &glow) {
  return glow.radius < gaussian_weights.size() && glow.threshold <= 255 && glow.spread <= 255 &&
         glow.gain <= 255 && glow.color <= 0xffffff;
}

inline constexpr unsigned glow_mask(std::uint32_t pixel, const Glow &glow) {
  const auto peak = std::max({(pixel >> 16) & 255, (pixel >> 8) & 255, pixel & 255});
  const auto alpha = pixel >> 24;
  if (peak >= glow.threshold) return alpha;
  if (peak + glow.spread <= glow.threshold) return 0;
  return (alpha * (peak + glow.spread - glow.threshold) + glow.spread / 2) / glow.spread;
}

inline void glow_pixels(const std::uint32_t *source, std::uint32_t *scratch, std::uint32_t *target,
                        int width, int height, const Glow &glow) {
  const auto pixels = std::size_t(width) * height;
  if (!glow.gain) {
    std::copy_n(source, pixels, target);
    return;
  }
  for (std::size_t i = 0; i < pixels; ++i) scratch[i] = glow_mask(source[i], glow) << 24;
  if (glow.radius) {
    gaussian_axis(scratch, target, width, height, glow.radius, false);
    gaussian_axis(target, scratch, width, height, glow.radius, true);
  }
  for (std::size_t i = 0; i < pixels; ++i) {
    const auto alpha = ((scratch[i] >> 24) * glow.gain + 127) / 255;
    auto word = source[i];
    if (alpha) {
      word = glow.color | (alpha << 24);
      freej_pixels::straight_over(word, source[i]);
    }
    target[i] = word;
  }
}

inline std::uint32_t opacity_alpha(std::uint32_t foreground, double opacity) {
  const auto alpha = std::uint32_t(std::lround((foreground >> 24) * opacity));
  return (foreground & 0x00ffffff) | (alpha << 24);
}

} // namespace freej_ops
