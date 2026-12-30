#include "engine/portable_operations.h"
#include "rgba_pixels.h"

#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
using namespace freej_ops;

void check(bool pass, const char *description) {
  if (!pass) {
    std::fprintf(stderr, "%s\n", description);
    std::exit(1);
  }
}

void registry() {
  check(!describe(2, Operation::straight_over), "unknown version accepted");
  check(!describe(1, Operation{}), "zero operation ID accepted");
  check(!describe(1, Operation(65535)), "unknown operation ID accepted");
  constexpr std::string_view names[] = {
    "native:brightness", "native:contrast", "native:saturation", "native:chroma-key",
    "native:crossfade", "native:wipe-left", "native:wipe-right", "native:wipe-up",
    "native:wipe-down", "native:luma-matte", "native:gaussian-blur", "native:source"
  };
  constexpr unsigned arities[] = {1, 1, 1, 1, 2, 2, 2, 2, 2, 3, 1, 0, 2, 0, 1, 1, 1, 1};
  for (unsigned i = 0; i < std::size(arities); ++i) {
    const auto id = Operation(i + 1);
    const auto *info = describe(1, id);
    check(info && info->arity == arities[i] && info->pure, "incorrect operation arity or purity");
    check(!permits(1, id, arities[i] + 1), "wrong input count accepted");
    check(!permits(1, id, arities[i], "native:brightness"), "plugin interpreted as native operation");
    if (i < std::size(names))
      check(native_operation(names[i]) == id && info->native_name == names[i], "public identifier changed");
  }
  check(native_operation("brightness") == Operation{} && native_operation("over") == Operation{} &&
        native_operation("") == Operation{}, "non-native alias accepted");
  check(permits(1, Operation::straight_over, 2), "straight over rejected");
  const auto *blur = describe(1, Operation::gaussian_blur);
  const auto *source = describe(1, Operation::checker);
  const auto *solid = describe(1, Operation::solid);
  const auto *kernel = describe(1, Operation::convolution);
  const auto *glow = describe(1, Operation::glow);
  const auto *sobel = describe(1, Operation::sobel);
  check(blur->border == Border::clamp && blur->alpha == Alpha::filter &&
        blur->quantization == Quantization::q14_per_axis, "incorrect blur domain");
  check(source->clock == Clock::generator_ns && source->extent == Extent::explicit_output &&
        source->seed == Seed::checker_xy_parity_alpha, "incorrect source domain");
  check(native_operation("native:solid") == Operation::solid && solid->clock == Clock::none &&
        solid->extent == Extent::explicit_output && solid->alpha == Alpha::preserve, "incorrect solid domain");
  check(native_operation("native:convolution3x3") == Operation::convolution && kernel->clock == Clock::none &&
        kernel->border == Border::clamp && kernel->alpha == Alpha::preserve &&
        kernel->quantization == Quantization::q8_8, "incorrect convolution domain");
  check(native_operation("native:glow") == Operation::glow && glow->clock == Clock::none &&
        glow->border == Border::clamp && glow->alpha == Alpha::straight_over, "incorrect glow domain");
  check(native_operation("native:invert") == Operation::invert && native_operation("invert0r") == Operation{} &&
        native_operation("native:sobel") == Operation::sobel && native_operation("sobel") == Operation{} &&
        sobel->border == Border::copy && sobel->alpha == Alpha::preserve, "incorrect filter identity or border");
}

void controls() {
  std::array<int, 8> u{};
  const std::array<double, 3> key{0.25, 0.5, 1};
  const auto inf = std::numeric_limits<double>::infinity();
  const auto nan = std::numeric_limits<double>::quiet_NaN();
  check(color_controls(Operation::brightness, -0.5, key, 0.5, 0.25, u) &&
        u == std::array{0, -127, 128, 64, 64, 128, 255, 0}, "incorrect byte quantization");
  check(color_controls(Operation::contrast, 1.25, key, 0, 1, u) &&
        u == std::array{1, 320, 0, 255, 64, 128, 255, 0}, "incorrect Q8.8 controls");
  check(!color_controls(Operation::checker, 0, key, 0, 0, u), "wrong control family accepted");
  check(!color_controls(Operation::contrast, -1, key, 0, 0, u), "negative contrast accepted");
  check(!color_controls(Operation::brightness, nan, key, 0, 0, u), "NaN brightness accepted");
  check(!color_controls(Operation::chroma_key, 0, {0, 0, inf}, 0, 0, u), "infinite key accepted");
  check(!color_controls(Operation::saturation, 0, key, inf, 0, u), "infinite threshold accepted");
  check(!color_controls(Operation::saturation, 0, key, 0, nan, u), "NaN softness accepted");
  check(!unit(nan) && !unit(-inf) && !unit(inf) && !unit(1.001), "invalid opacity accepted");
}

void clocks() {
  unsigned value = 99;
  const auto max = std::numeric_limits<std::int64_t>::max();
  check(!transition_progress(-1, 0, 1, value) && !transition_progress(0, -1, 1, value) &&
        !transition_progress(0, 0, -1, value) && !transition_progress(0, 0, 0, value),
        "invalid transition clock accepted");
  check(transition_progress(3, 5, 10, value) && value == 0, "pre-start transition changed");
  check(transition_progress(4, 3, 3, value) && value == 21845, "Q16 progress rounded incorrectly");
  check(transition_progress(max - 1, 0, max, value) && value == 65535, "long clock Q16 overflow");
  check(transition_progress(max, 1, 1, value) && value == 65536, "transition exceeds final progress");
  check(!spatial_phase(-1, value), "negative spatial clock accepted");
  check(spatial_phase(258999999, value) && value == 2, "wrong spatial phase after wrap");
  std::int64_t tick;
  check(spatial_nanoseconds(0.2559999999, tick) && spatial_phase(tick, value) && value == 255,
        "generator clock rounded across wrap");
  check(spatial_nanoseconds(0.256, tick) && spatial_phase(tick, value) && value == 0,
        "generator phase did not wrap");
  check(!spatial_nanoseconds(-1, tick) && !spatial_nanoseconds(0x1p63 / 1e9, tick),
        "out-of-range generator clock accepted");
  check(spatial_phase(258999999, value), "valid integer generator clock rejected");
  check(checker_pixel(8, 3, value, 0x7f090503) == 0x7f0d0a00, "checker seed layout changed");
  check(checker_pixel(0, 3, value, 0x00090503) == 0x00050aff, "checker lost hidden RGB");
  check(Generator{Operation::solid, 0x12348700}.pixel(8, 3) == 0x00123487, "solid lost hidden RGB");
  check(gaussian_weights[2] == std::array{6596, 4001, 893, 0, 0, 0, 0, 0, 0}, "Q14 coefficients changed");
}

void pixels() {
  std::uint64_t bytes = 0;
  const auto max = std::numeric_limits<std::uint64_t>::max();
  check(!image_bytes(0, 1, max, bytes) && !image_bytes(max, 1, max, bytes) &&
        !image_bytes(1, max, max, bytes), "overflow or empty allocation accepted");
  check(image_bytes(8192, 2048, 64 * 1024 * 1024, bytes) && bytes == 67108864,
        "exact payload limit rejected");
  check(packed_extent(8192, 2048) && !packed_extent(8192, 2049) && !packed_extent(8193, 1),
        "packed extent limits changed");
  std::size_t pitch = 0;
  PixelStorage rows{20, 12, -12, PixelEncoding::bgra_bytes};
  check(!check_rows(8, 2, 12, rows, pitch) && pitch == 12, "valid bottom-up pitch rejected");
  rows.first_row = 13;
  check(check_rows(8, 2, 12, rows, pitch), "top row exceeded buffer with negative stride");
  rows.first_row = 11;
  check(check_rows(8, 2, 12, rows, pitch), "bottom row preceded buffer");
  rows = {20, 0, 12, PixelEncoding::rgba_bytes};
  check(!check_rows(8, 2, 12, rows, pitch) && pitch == 12, "valid padded rows rejected");
  check(check_rows(8, 2, 8, rows, pitch), "stride disagrees with layout");
  rows = {20, 0, std::numeric_limits<std::int64_t>::min(), PixelEncoding::argb_bytes};
  check(check_rows(8, 2, 12, rows, pitch), "extreme negative stride accepted");
  std::array<std::uint8_t, 4> rgba{};
  freej_pixels::pack_rgba(rgba.data(), 0x00123456);
  check(rgba == std::array<std::uint8_t, 4>{0x12, 0x34, 0x56, 0}, "RGBA pack changed hidden RGB");
  if constexpr (std::endian::native == std::endian::little)
    check(std::bit_cast<decltype(rgba)>(std::uint32_t(0x00123456)) ==
          std::array<std::uint8_t, 4>{0x56, 0x34, 0x12, 0}, "little-endian ARGB word isn't BGRA");
  auto under = std::uint32_t(0x00406080);
  freej_pixels::straight_over(under, opacity_alpha(0xffabcdef, 0));
  check(under == 0x00406080, "transparent source lost destination hidden RGB");
  freej_pixels::straight_over(under, opacity_alpha(0xffabcdef, 0.5));
  check(under == 0x80abcdef, "double opacity alpha quantization changed");
}
}

int main(int argc, char **argv) {
  if (argc != 2) return 2;
  const std::string_view name = argv[1];
  if (name == "registry") registry();
  else if (name == "controls") controls();
  else if (name == "clocks") clocks();
  else if (name == "pixels") pixels();
  else return 2;
  std::printf("portable operation %s passed\n", argv[1]);
}
