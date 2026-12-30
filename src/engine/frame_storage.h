#ifndef FREEJ_FRAME_STORAGE_H
#define FREEJ_FRAME_STORAGE_H

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <atomic>
#include <optional>
#include <vector>
#include "../media/nv12.h"
#include "../svg_raster_placement.h"

class Layer;
class ImageLayer;
class ViewPort;
class Blitter;
namespace freej_media {struct Nv12;}

namespace freej_engine {
class StillFilterCache;
struct LiveShow;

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
  std::shared_ptr<const freej_media::Nv12> planes;
  bool retained_svg = false;
};

using FrameLease = std::shared_ptr<const Frame>;

// The producer serializes prepare, publish, and clear. Readers may hold an
// immutable generation across later publishes and destruction of the producer.
class FrameStore {
public:
  FrameStore();
  ~FrameStore();
  FrameStore(const FrameStore &) = delete;
  FrameStore &operator=(const FrameStore &) = delete;
  std::shared_ptr<Frame> prepare(const void *pixels, FrameLayout layout);
  __attribute__((visibility("hidden"))) std::shared_ptr<Frame> prepare_planes(std::shared_ptr<const freej_media::Nv12> planes) {
    if(!planes || !planes->valid())return {};
    auto frame=std::make_shared<Frame>();
    frame->layout={planes->visible_width(),planes->visible_height(),std::size_t(planes->visible_width())*4,FrameFormat::rgba32};
    frame->planes=std::move(planes);
    return frame;
  }
  void publish(std::shared_ptr<Frame> frame);
  FrameLease acquire() const;
  void clear();

private:
  friend struct FrameAccess;
  friend class ::ImageLayer;
  std::unique_ptr<StillFilterCache> still_cache_;
  std::shared_ptr<LiveShow> live_show_;
  // Viewport-local placement belongs to the Layer's private state. Detach
  // releases it while published source frames can outlive that attachment.
  std::optional<freej_svg::Placement> svg_placement_;
  std::atomic<bool> source_exposed_{false};
  std::uint64_t source_revision_=1;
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
  __attribute__((visibility("hidden"))) static const std::optional<freej_svg::Placement> &
      svg_placement(const Layer &layer);
  __attribute__((visibility("hidden"))) static void set_svg_placement(
      Layer &layer, std::optional<freej_svg::Placement> placement);
  static FrameLease layer(const Layer &layer);
  __attribute__((visibility("hidden"))) static FrameLease raw_layer(const Layer &layer);
  __attribute__((visibility("hidden"))) static FrameLease cpu(FrameLease frame) {
    if(!frame || !frame->planes || !frame->pixels.empty())return frame;
    auto result=std::make_shared<Frame>(*frame);
    result->pixels=frame->planes->rgb();
    return result;
  }
  static std::shared_ptr<LiveShow> &live_show(ViewPort &viewport);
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
