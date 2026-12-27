#pragma once

#include <SDL3/SDL.h>
#include <cstdint>
#include <memory>
#include <string_view>
#include <vector>

namespace freej_preview {

using Frames = std::vector<int>;
Frames parse_frames(std::string_view text);

class Sheet {
public:
  using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;
  Sheet(const Frames &frames, int width, int height);
  bool wants(std::int64_t index) const;
  // Borrow native 0xAARRGGBB pixels for this call only.
  void capture(const void *pixels, int pitch);
  Surface finish();

private:
  SDL_Rect tile(int index) const;
  Frames frames_;
  int width_, height_, columns_, cell_, tile_width_, tile_height_;
  std::size_t next_ = 0;
  Surface surface_{nullptr, SDL_DestroySurface};
};

}
