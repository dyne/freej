// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "engine/frame_diagnostics.h"
#include "engine/frame_storage.h"
#include <SDL3/SDL.h>

namespace freej_show {
using freej_engine::FrameLease;
using freej_engine::observation::PixelObserver;

struct ObservedPixels {
  FrameLease frame;
  std::uint64_t download_bytes=0;
};

inline FrameLease copy_show_pixels(const SDL_Surface &source,std::uint64_t index,
                                  std::chrono::nanoseconds timestamp,PixelObserver observer) {
  namespace observation=freej_engine::observation;
  observation::Phase packing(observation::Stage::pack,{index,{},observer});
  auto frame=std::make_shared<freej_engine::Frame>();
  const auto stride=std::size_t(source.w)*4;
  frame->layout={unsigned(source.w),unsigned(source.h),stride,freej_engine::FrameFormat::bgra32};
  frame->generation=index+1;
  frame->timestamp=timestamp;
  frame->pixels.resize(std::size_t(source.w)*source.h);
  if(!SDL_ConvertPixels(source.w,source.h,source.format,source.pixels,source.pitch,
                        SDL_PIXELFORMAT_ARGB8888,frame->pixels.data(),int(stride)))
    throw std::runtime_error(std::string("pack show pixels: ")+SDL_GetError());
  packing.payload(frame->pixels.size()*sizeof(std::uint32_t));
  return frame;
}

inline auto show_pixel_surface(const freej_engine::Frame &frame) {
  const auto &layout=frame.layout;
  std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> surface{
    SDL_CreateSurfaceFrom(int(layout.width),int(layout.height),SDL_PIXELFORMAT_ARGB8888,
                         const_cast<std::uint32_t*>(frame.pixels.data()),int(layout.stride_bytes)),
    SDL_DestroySurface};
  if(!surface)throw std::runtime_error(std::string("wrap show pixels: ")+SDL_GetError());
  return surface;
}

// Show pixels have native ARGB words. The public callback and raw capture
// require top-down RGBA bytes, even when the host byte order differs.
inline void show_rgba(const freej_engine::Frame &frame,std::vector<std::uint8_t> &rgba,
                      std::uint64_t index,PixelObserver observer) {
  namespace observation=freej_engine::observation;
  observation::Phase packing(observation::Stage::pack,{index,{},observer});
  const auto &layout=frame.layout;
  rgba.resize(std::size_t(layout.width)*layout.height*4);
  if(!SDL_ConvertPixels(int(layout.width),int(layout.height),SDL_PIXELFORMAT_ARGB8888,
                        frame.pixels.data(),int(layout.stride_bytes),SDL_PIXELFORMAT_RGBA32,
                        rgba.data(),int(layout.width)*4))
    throw std::runtime_error(std::string("convert show pixels: ")+SDL_GetError());
  packing.payload(rgba.size());
}

// The producer holds the only cache. Readers can retain the current and one
// prior CPU generation. A delayed reader holds no device token or window.
// All publication and acquisition happens on the owning show thread.
class ShowObservation {
public:
  void publish(std::uint64_t index) {
    index_=index;
    current_.reset();
  }
  void reset() {
    index_.reset();
    current_.reset();
  }
  std::uint64_t index() const { return index_.value(); }
  template<class Materialize>
  FrameLease read(PixelObserver observer,Materialize materialize) {
    namespace observation=freej_engine::observation;
    if(!index_)throw std::logic_error("no committed show frame");
    observation::Phase transfer(observation::Stage::transfer,{*index_,{},observer});
    if(current_) {
      transfer.payload(0);
      return current_;
    }
    const auto slot=std::find_if(retained_.begin(),retained_.end(),[](const auto &frame) {
      return frame.expired();
    });
    if(slot==retained_.end())throw std::runtime_error("show pixel observers still hold two generations");
    auto result=materialize();
    transfer.payload(result.download_bytes);
    if(!result.frame)throw std::runtime_error("could not observe show pixels");
    current_=std::move(result.frame);
    *slot=current_;
    return current_;
  }
private:
  std::optional<std::uint64_t> index_;
  FrameLease current_;
  std::array<std::weak_ptr<const freej_engine::Frame>,2> retained_;
};
}
