// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <charconv>
#include <cstdint>
#include <filesystem>
#include <limits>
#include <numeric>
#include <optional>
#include <stdexcept>
#include <string_view>

namespace freej_show {

struct Ratio {
  std::int64_t num = 0, den = 1;
};

inline std::int64_t nonnegative_integer(std::string_view text) {
  std::int64_t value = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{} || end != text.data() + text.size() || value < 0)
    throw std::invalid_argument("expected a nonnegative integer");
  return value;
}

inline Ratio parse_time(std::string_view text) {
  const auto slash = text.find('/');
  if (slash != text.npos) {
    const auto den = nonnegative_integer(text.substr(slash + 1));
    if (den < 1 || den > 1000000)
      throw std::invalid_argument("expected a denominator from 1 to 1000000");
    const auto num = nonnegative_integer(text.substr(0, slash));
    if (num > 1000000000000)
      throw std::invalid_argument("time or cadence is too large");
    return {num, den};
  }
  const auto dot = text.find('.');
  const auto whole = nonnegative_integer(text.substr(0, dot));
  if (whole > 1000000)
    throw std::invalid_argument("time or cadence is too large");
  if (dot == text.npos) return {whole, 1};
  const auto fraction = text.substr(dot + 1);
  if (fraction.size() > 6)
    throw std::invalid_argument("expected at most six decimal places");
  const auto tail = nonnegative_integer(fraction);
  std::int64_t den = 1;
  for (std::size_t n = 0; n < fraction.size(); ++n) den *= 10;
  return {whole * den + tail, den};
}

inline bool valid_canvas(std::int64_t width, std::int64_t height, int max_side) {
  return width >= 1 && height >= 1 && width <= max_side && height <= max_side &&
         width * height <= 16777216;
}

inline bool valid_cadence(Ratio rate, bool allow_sub_hz = false) {
  if (rate.den <= 0 || rate.num <= 0 || (!allow_sub_hz && rate.num < rate.den))
    return false;
  const auto whole = rate.num / rate.den;
  return whole < 240 || (whole == 240 && rate.num % rate.den == 0);
}

inline Ratio reduced(Ratio value) {
  const auto divisor = std::gcd(value.num, value.den);
  return {value.num / divisor, value.den / divisor};
}

// Count the ticks whose start time is in [0, duration). Cancel common
// factors first so the same signed range is available on either host.
inline std::optional<std::int64_t> frame_count(Ratio duration, Ratio rate) {
  if (duration.num <= 0 || duration.den <= 0 || !valid_cadence(rate, true))
    return std::nullopt;
  duration = reduced(duration);
  rate = reduced(rate);
  const auto a = std::gcd(duration.num, rate.den);
  const auto b = std::gcd(rate.num, duration.den);
  duration.num /= a;
  rate.den /= a;
  rate.num /= b;
  duration.den /= b;
  constexpr auto max = std::numeric_limits<std::int64_t>::max();
  if (duration.num > max / rate.num || duration.den > max / rate.den)
    return std::nullopt;
  const auto num = duration.num * rate.num;
  const auto den = duration.den * rate.den;
  return num / den + (num % den != 0);
}

inline bool local_script(const std::filesystem::path &path) {
  std::error_code error;
  return std::filesystem::is_regular_file(path, error);
}

enum class OutputAccess { new_file, replace_regular };
enum class OutputError { none, filename, parent, exists, file_type, lookup };

struct OutputCheck {
  OutputError error;
  bool existing = false;
  std::error_code cause{};
};

// Validate an absolute, host-decoded path. The delivery adapter keeps its own
// publication and collision checks for changes after admission.
inline OutputCheck check_output(const std::filesystem::path &path, OutputAccess access) {
  if (path.filename().empty()) return {OutputError::filename};
  std::error_code error;
  if (!std::filesystem::is_directory(path.parent_path(), error)) return {OutputError::parent};
  const auto status = std::filesystem::symlink_status(path, error);
  if (status.type() == std::filesystem::file_type::not_found &&
      (!error || error == std::errc::no_such_file_or_directory))
    return {OutputError::none};
  if (error || !std::filesystem::status_known(status) || status.type() == std::filesystem::file_type::unknown)
    return {OutputError::lookup, false, error ? error : std::make_error_code(std::errc::io_error)};
  if (access == OutputAccess::new_file) return {OutputError::exists};
  if (!std::filesystem::is_regular_file(status)) return {OutputError::file_type};
  return {OutputError::none, true};
}

}
