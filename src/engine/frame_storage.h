#ifndef FREEJ_FRAME_STORAGE_H
#define FREEJ_FRAME_STORAGE_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

class Layer;
class ViewPort;
class Blitter;

namespace freej_engine {

enum class FrameFormat { rgba32, bgra32, argb32 };

struct FrameLayout {
  unsigned width;
  unsigned height;
  std::size_t stride_bytes;
  FrameFormat format;
};

struct Frame {
  FrameLayout layout{};
  std::uint64_t generation = 0;
  std::chrono::nanoseconds timestamp{};
  std::vector<std::uint32_t> pixels;
  std::uint64_t source_incarnation = 0;
};

using FrameLease = std::shared_ptr<const Frame>;

// The producer serializes prepare, publish, and clear. Readers may hold an
// immutable generation across later publishes and destruction of the producer.
class FrameStore {
public:
  FrameStore();
#if defined(__GNUC__)
  __attribute__((visibility("hidden")))
#endif
  ~FrameStore()=default;
  FrameStore(const FrameStore &) = delete;
  FrameStore &operator=(const FrameStore &) = delete;
  std::shared_ptr<Frame> prepare(const void *pixels, FrameLayout layout);
  void publish(std::shared_ptr<Frame> frame);
  FrameLease acquire() const;
  void clear();

private:
  friend struct FrameAccess;
  std::shared_ptr<Frame> current_;
  std::shared_ptr<Frame> reusable_;
  std::uint64_t generation_ = 0;
  const std::uint64_t incarnation_;
  std::uint64_t observed_incarnation_=0,observed_generation_=0;
};

struct FramePlacement {
  bool enabled = false;
  int x = 0, y = 0, width = 0, height = 0, fit = 0;
  std::uint8_t opacity = 255;
};

struct FrameAccess {
  // Caller holds the owning layer lock, as for CPU blitting.
  static FramePlacement placement(const Blitter &blitter);
  static FrameLease layer(const Layer &layer);
  static FrameLease viewport(const ViewPort &viewport);
#if defined(__GNUC__)
  __attribute__((visibility("hidden")))
#endif
  static void clear_legacy_picture(ViewPort &viewport);
  static void capture(ViewPort &viewport);
  static void capture(ViewPort &viewport, bool force);
};

}

#endif
