#pragma once
#include <cstdint>
#include <limits>

namespace freej_gpu {
// Payload bytes owned by this device, including idle reusable allocations.
// Driver-private metadata/alignment are not an RSS estimate.
struct ResourceStats {
  std::uint64_t limit = 64*1024*1024, bytes = 0, peak_bytes = 0;
  std::uint64_t allocations = 0, releases = 0, fences = 0, fence_releases = 0;
  std::uint64_t inflight = 0, peak_inflight = 0, submitted = 0, cancelled = 0;
  std::uint64_t completion_queries = 0, held_signals = 0;
  std::uint64_t downloads = 0, download_bytes = 0;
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
