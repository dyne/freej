#include "frame_storage.h"
#include "frame_diagnostics.h"
#include "still_filter_cache.h"
#include "surface_lock.h"
#include "live_viewport.h"
#include "../media/nv12.h"

#include <cstring>
#include <limits>
#include <utility>
#include <atomic>
#include <stdexcept>
#include <mutex>

#include <layer.h>
#include <screen.h>

namespace freej_engine {

namespace { std::atomic<const LiveViewportHooksV1*> live_hooks{nullptr}; }
namespace { std::mutex live_mutex;std::vector<LiveCpuEntry> live_screens; }
void register_live_viewport_v1(const LiveViewportHooksV1 *hooks) {
  const LiveViewportHooksV1 *expected=nullptr;
  if (!live_hooks.compare_exchange_strong(expected,hooks) && expected!=hooks)
    throw std::logic_error("live viewport hooks cannot be replaced");
}
const LiveViewportHooksV1 *live_viewport_hooks() { return live_hooks.load(); }
bool live_viewport_attached(const ViewPort &screen) {
  if(!live_hooks.load())return false;
  std::lock_guard lock(live_mutex);
  return std::find_if(live_screens.begin(),live_screens.end(),[&](auto entry){return entry.screen==&screen;})!=live_screens.end();
}
void mark_live_viewport(const ViewPort &screen,bool attached) {
  std::lock_guard lock(live_mutex);
  auto it=std::find_if(live_screens.begin(),live_screens.end(),[&](auto entry){return entry.screen==&screen;});
  if(attached){if(it==live_screens.end())live_screens.push_back({&screen});}
  else if(it!=live_screens.end())live_screens.erase(it);
}

namespace {
std::uint64_t next_incarnation() {
  static std::atomic<std::uint64_t> next{0};
  auto value = next.load();
  do {
    if (value == std::numeric_limits<std::uint64_t>::max())
      throw std::overflow_error("frame source incarnation exhausted");
  } while (!next.compare_exchange_weak(value, value + 1));
  return value + 1;
}
}

FrameStore::FrameStore() : incarnation_(next_incarnation()) {}
FrameStore::~FrameStore()=default;

std::shared_ptr<Frame> FrameStore::prepare(const void *pixels, FrameLayout layout) {
  constexpr std::size_t pixel_bytes = sizeof(std::uint32_t);
  if (!pixels || !layout.width || !layout.height ||
      layout.width > std::numeric_limits<std::size_t>::max() / pixel_bytes)
    return {};
  const std::size_t row = layout.width * pixel_bytes;
  if (layout.stride_bytes < row || row > std::numeric_limits<std::size_t>::max() / layout.height ||
      layout.stride_bytes > std::numeric_limits<std::size_t>::max() / layout.height)
    return {};

  auto frame = reusable_ && reusable_.unique() ? std::move(reusable_) : std::make_shared<Frame>();
  frame->planes.reset();
  frame->retained_svg = false;
  frame->layout = {layout.width, layout.height, row, layout.format};
  frame->pixels.resize(row / pixel_bytes * layout.height);
  const auto *source = static_cast<const char *>(pixels);
  auto *target = reinterpret_cast<char *>(frame->pixels.data());
  observation::Phase copying(observation::Stage::pack);
  if (row == layout.stride_bytes) {
    std::memcpy(target, source, row * layout.height);
  } else {
    for (unsigned line = 0; line < layout.height; ++line)
      std::memcpy(target + line * row, source + line * layout.stride_bytes, row);
  }
  copying.payload(row * layout.height);
  return frame;
}

void FrameStore::publish(std::shared_ptr<Frame> frame) {
  observed_incarnation_=observed_generation_=0;
  if (frame) {
    frame->source_incarnation = incarnation_;
    frame->generation = ++generation_;
    frame->timestamp = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch());
  }
  reusable_ = std::atomic_exchange(&current_, std::move(frame));
  if (reusable_ && reusable_->retained_svg) reusable_.reset();
}

FrameLease FrameStore::acquire() const {
  return std::atomic_load(&current_);
}

void FrameStore::clear() {
  publish({});
  reusable_.reset();
}

FrameLease FrameAccess::layer(const Layer &layer) {
  const auto current=layer.frames_->acquire();
  if(!current || !current->planes || !current->pixels.empty())return current;
  // Caller holds the layer lock. CPU readers get an owned canonical view.
  // An override must not replace the publication: restoring the earlier null
  // pointer must still reveal the original immutable plane generation.
  auto materialized=std::make_shared<Frame>(*current);
  materialized->pixels=current->planes->rgb();
  auto &mutable_layer=const_cast<Layer &>(layer);
  if(!mutable_layer.buffer) {
    mutable_layer.buffer=materialized->pixels.empty()?nullptr:materialized->pixels.data();
    std::atomic_store(&mutable_layer.frames_->current_,materialized);
  }
  return materialized;
}

FrameLease FrameAccess::viewport(const ViewPort &viewport) {
  return viewport.frames_->acquire();
}

std::shared_ptr<LiveShow> &FrameAccess::live_show(ViewPort &viewport) {
  return viewport.frames_->live_show_;
}

void FrameAccess::capture(ViewPort &viewport) { capture(viewport, false); }

void FrameAccess::capture(ViewPort &viewport, bool force) {
  if (!force && !viewport.encoders.len()) {
    if (viewport.capture_active_) {
      viewport.frames_->clear();
      viewport.capture_active_ = false;
    }
    return;
  }
  LiveSnapshotV1 snapshot;
  if(live_viewport(viewport,LiveViewportOp::snapshot,&snapshot)) {
    if(!snapshot.frame) {viewport.frames_->clear();viewport.capture_active_=false;return;}
    const auto &source=*snapshot.frame;
    if(viewport.frames_->observed_incarnation_==source.source_incarnation &&
       viewport.frames_->observed_generation_==source.generation)
      return;
    const auto format=viewport.get_pixel_format()==ViewPort::BGRA32?FrameFormat::bgra32:
        viewport.get_pixel_format()==ViewPort::ARGB32?FrameFormat::argb32:FrameFormat::rgba32;
    auto frame=std::make_shared<Frame>(source);
    frame->layout.format=format;
    frame->generation=++viewport.frames_->generation_;
    frame->source_incarnation=viewport.frames_->incarnation_;
    viewport.frames_->reusable_=std::atomic_exchange(&viewport.frames_->current_,std::move(frame));
    viewport.frames_->observed_incarnation_=source.source_incarnation;
    viewport.frames_->observed_generation_=source.generation;
    viewport.capture_active_=true;
    return;
  }
  const SurfaceLock display(viewport);
  if (!display)
    return;

  // These viewports expose 32-bit scanlines using the geometry pitch.
  const auto pixel_format = viewport.get_pixel_format();
  const FrameFormat format = pixel_format == ViewPort::BGRA32 ? FrameFormat::bgra32 :
      pixel_format == ViewPort::ARGB32 ? FrameFormat::argb32 : FrameFormat::rgba32;
  viewport.frames_->publish(viewport.frames_->prepare(viewport.get_surface(),
      {viewport.geo.w, viewport.geo.h, viewport.geo.bytewidth, format}));
  viewport.capture_active_ = true;
}

}
