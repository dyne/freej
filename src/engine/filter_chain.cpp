#include "filter_chain.h"
#include "frame_diagnostics.h"
#include <frei0r_freej.h>
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace freej_engine {
void FilterChain::add(std::shared_ptr<FilterInstance> instance) {
#ifdef WITH_FREI0R
  auto *effect = instance ? dynamic_cast<Freior *>(instance->proto) : nullptr;
  if (!effect || effect->info.plugin_type != F0R_PLUGIN_TYPE_FILTER)
    throw std::runtime_error("layer.add_filter requires a one-input frei0r filter");
  filters_.push_back(std::move(instance));
#else
  throw std::runtime_error("frei0r filters are unavailable");
#endif
}

freej_mixer::Frame FilterChain::process(freej_mixer::Frame frame, double seconds) {
  if (filters_.empty()) return frame;
  if (!frame.pixels || frame.width < 8 || frame.height < 8 || frame.width > 2048 ||
      frame.height > 2048 || frame.width % 8 || frame.height % 8 || frame.pitch < frame.width*4)
    throw std::runtime_error("frei0r layer geometry requires multiples of 8 in [8, 2048]");
  // Freior::dispatch takes a private aligned copy before invoking any plugin.
  // Borrow a tight source up to that copy unless preparing the chain could
  // invalidate it (for instance, a previous output fed back at a new size).
  const std::uint32_t *pixels;
  const auto address = reinterpret_cast<std::uintptr_t>(frame.pixels);
  const auto aliases_output = [address](const auto &filter) {
    const auto start = reinterpret_cast<std::uintptr_t>(filter->outframe);
    const auto bytes = std::size_t(filter->frame_width_) * filter->frame_height_ * 4;
    return start && address >= start && address - start < bytes;
  };
  if (frame.pitch == frame.width*4 && address % alignof(std::uint32_t) == 0 &&
      std::none_of(filters_.begin(), filters_.end(), aliases_output)) {
    pixels = static_cast<const std::uint32_t *>(frame.pixels);
  } else {
    observation::Phase packing(observation::Stage::pack);
    const auto size = std::size_t(frame.width)*frame.height;
    if (size > packed_.capacity()) packing.count(observation::Counter::allocations, 1);
    packed_.resize(size);
    for (int row=0; row<frame.height; ++row)
      std::memcpy(packed_.data()+std::size_t(row)*frame.width,
        static_cast<const unsigned char *>(frame.pixels)+std::size_t(row)*frame.pitch,
        std::size_t(frame.width)*4);
    packing.payload(size * 4);
    pixels = packed_.data();
  }
  for (const auto &filter : filters_) {
    if (!filter->active) continue;
    if (!filter->prepare_frame(frame.width, frame.height))
      throw std::runtime_error("cannot prepare frei0r layer filter");
#ifdef WITH_FREI0R
    Frei0rFrame input{pixels, unsigned(frame.width), unsigned(frame.height)};
    observation::live([](auto &work) { ++work.filters; });
    pixels = filter->process_frames_at(seconds, &input, 1);
    if (!pixels) throw std::runtime_error("cannot process frei0r layer filter");
#endif
  }
  return {const_cast<std::uint32_t *>(pixels), frame.width, frame.height, frame.width*4};
}
}
