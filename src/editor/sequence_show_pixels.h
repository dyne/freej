// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "media.h"
#include "../engine/frame_storage.h"
#include <SDL3/SDL.h>
#include <limits>

namespace freej_edit {

inline bool packed_show_pixels(const freej_engine::Frame &frame) {
  const auto &layout=frame.layout;
  return layout.format==freej_engine::FrameFormat::bgra32 && !frame.planes &&
      layout.stride_bytes==std::size_t(layout.width)*4 &&
      frame.pixels.size()==std::size_t(layout.width)*layout.height;
}

// Show clips have always supplied flattened, opaque RGB to the sequence.
// A conversion honors the producer's layout and does not read scanline padding.
inline void show_rgb24(const freej_engine::Frame &frame,VideoPicture &picture,
    const std::function<void()> &checkpoint) {
  const auto &layout=frame.layout;
  const auto row=std::size_t(layout.width)*4;
  if (!layout.width || !layout.height || frame.planes || layout.stride_bytes<row ||
      layout.stride_bytes>std::numeric_limits<int>::max() ||
      layout.stride_bytes>std::numeric_limits<std::size_t>::max()/layout.height ||
      (layout.height-1)*layout.stride_bytes+row>frame.pixels.size()*sizeof(std::uint32_t))
    throw Error("media_error","/show","show viewport storage does not match its layout");
  auto format=SDL_PIXELFORMAT_ARGB8888;
  if (layout.format==freej_engine::FrameFormat::rgba32) format=SDL_PIXELFORMAT_RGBA32;
  if (layout.format==freej_engine::FrameFormat::argb32) format=SDL_PIXELFORMAT_ARGB32;
  const auto *pixels=reinterpret_cast<const std::uint8_t *>(frame.pixels.data());
  const auto stride=layout.width*3;
  picture.rgb.resize(std::size_t(stride)*layout.height);
  for (unsigned y=0;y<layout.height;++y) {
    if (checkpoint && y%64==0) checkpoint();
    if (!SDL_ConvertPixels(layout.width,1,format,pixels+std::size_t(y)*layout.stride_bytes,
          layout.stride_bytes,SDL_PIXELFORMAT_RGB24,picture.rgb.data()+std::size_t(y)*stride,stride))
      throw Error("media_error","/show",SDL_GetError());
  }
}

}
