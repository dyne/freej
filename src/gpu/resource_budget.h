#pragma once
#include "../rgba_pixels.h"
#include <charconv>
#include <cstdlib>
#include <cstdint>
#include <limits>
#include <string_view>

namespace freej_gpu {
inline constexpr std::uint64_t mib = 1024 * 1024;
inline constexpr std::uint64_t default_resource_budget = 64 * mib;
inline constexpr std::uint64_t max_editor_budget_mib = 1024;

inline std::uint64_t editor_resource_budget(std::string_view setting) {
  std::uint64_t requested = 0;
  if (!setting.empty()) {
    const auto end = setting.data() + setting.size();
    const auto parsed = std::from_chars(setting.data(), end, requested);
    if (parsed.ec == std::errc{} && parsed.ptr == end && requested >= 1 && requested <= max_editor_budget_mib)
      return requested * mib;
  }
  return default_resource_budget;
}

inline std::uint64_t configured_editor_budget() {
  // SDL GPU exposes device identity, but no memory budget for its selected
  // device. An explicit setting controls FreeJ's payload cap for this process.
  static const auto budget = [] {
    const auto *setting = std::getenv("FREEJ_EDITOR_GPU_BUDGET_MIB");
    return editor_resource_budget(setting ? setting : "");
  }();
  return budget;
}

inline constexpr bool rgba_resource_bytes(std::uint64_t width, std::uint64_t height, std::uint64_t &bytes) {
  return freej_pixels::image_bytes(width, height, std::numeric_limits<std::uint32_t>::max(), bytes);
}

inline constexpr bool add_resource_bytes(std::uint64_t &total, std::uint64_t bytes, unsigned copies = 1) {
  if (copies && bytes > (std::numeric_limits<std::uint64_t>::max() - total) / copies)
    return false;
  total += bytes * copies;
  return true;
}

inline constexpr bool add_upload_bytes(std::uint64_t &total, std::uint64_t rgba, std::uint64_t planes = 0) {
  // Packed images have a texture and upload buffer. NV12 also has a
  // converted RGBA target, with a plane texture and matching upload buffer.
  auto upload = rgba;
  return add_resource_bytes(upload, planes ? planes : rgba, planes ? 2 : 1) &&
         add_resource_bytes(total, upload);
}

inline constexpr bool add_frame_bytes(std::uint64_t &total, std::uint64_t rgba, bool target, bool scratch, bool readback) {
  return add_resource_bytes(total, rgba, unsigned(target) + unsigned(scratch) + unsigned(readback));
}

// Payload bytes owned by this device, including idle reusable allocations.
// Driver-private metadata/alignment are not an RSS estimate.
struct ResourceStats {
  std::uint64_t limit = default_resource_budget, bytes = 0, peak_bytes = 0;
  std::uint64_t allocations = 0, releases = 0, fences = 0, fence_releases = 0;
  std::uint64_t inflight = 0, peak_inflight = 0, submitted = 0, cancelled = 0;
  std::uint64_t completion_queries = 0, held_signals = 0, drains = 0;
  std::uint64_t downloads = 0, download_bytes = 0;
  std::uint64_t download_logical_bytes = 0, nv12_downloads = 0;
};
inline bool fits(const ResourceStats &stats, std::uint64_t bytes) {
  return stats.bytes <= stats.limit && bytes <= stats.limit - stats.bytes;
}
inline void allocated(ResourceStats &stats, std::uint64_t bytes) {
  stats.bytes += bytes;
  if (stats.bytes > stats.peak_bytes) stats.peak_bytes = stats.bytes;
  ++stats.allocations;
}
inline void released(ResourceStats &stats, std::uint64_t bytes) {
  stats.bytes -= bytes; ++stats.releases;
}
}
