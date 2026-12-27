#include "preview_sheet.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <string>

namespace freej_preview {
namespace {
constexpr int edge = 384, gap = 4, caption = 26;
void check(bool ok) {
  if (!ok) throw std::runtime_error(std::string("preview sheet: ") + SDL_GetError());
}
}

Frames parse_frames(std::string_view text) {
  Frames frames;
  for (;;) {
    const auto comma = text.find(',');
    const auto token = text.substr(0, comma);
    unsigned value = 0;
    const auto end = token.data() + token.size();
    const auto parsed = std::from_chars(token.data(), end, value);
    if (parsed.ec != std::errc{} || parsed.ptr != end || value >= 10000000 ||
        frames.size() >= 16 || (!frames.empty() && int(value) <= frames.back()))
      throw std::invalid_argument("expected 1..16 increasing frame numbers below 10000000, separated by commas");
    frames.push_back(int(value));
    if (comma == text.npos) return frames;
    text.remove_prefix(comma + 1);
  }
}

Sheet::Sheet(const Frames &frames, int width, int height)
    : frames_(frames), width_(width), height_(height) {
  const int count = int(frames.size());
  if (count < 1 || count > 16 || width < 1 || height < 1)
    throw std::invalid_argument("invalid preview sheet dimensions");
  columns_ = count == 3 ? 3 : int(std::ceil(std::sqrt(count)));
  const int rows = (count + columns_ - 1) / columns_;
  const double scale = std::min(1.0, double(edge) / std::max(width, height));
  tile_width_ = std::max(1, int(std::round(width * scale)));
  tile_height_ = std::max(1, int(std::round(height * scale)));
  cell_ = std::max(80, tile_width_) + gap;
  surface_.reset(SDL_CreateSurface(columns_ * cell_ + gap, rows * (tile_height_ + caption) + gap,
                                   SDL_PIXELFORMAT_XRGB8888));
  check(bool(surface_));
  // SDL's built-in bitmap font works without a window or installed fonts.
  std::unique_ptr<SDL_Renderer, decltype(&SDL_DestroyRenderer)> renderer(
      SDL_CreateSoftwareRenderer(surface_.get()), SDL_DestroyRenderer);
  check(bool(renderer));
  auto *r = renderer.get();
  check(SDL_SetRenderDrawColor(r, 24, 26, 30, 255) && SDL_RenderClear(r));
  check(SDL_SetRenderDrawColor(r, 232, 236, 243, 255));
  const float font = tile_width_ >= 144 ? 2.0f : 1.0f;
  check(SDL_SetRenderScale(r, font, font));
  for (int i = 0; i < count; ++i) {
    const auto rect = tile(i);
    const auto label = "#" + std::to_string(frames[i]);
    check(SDL_RenderDebugText(r, (rect.x + rect.w / 2) / font - int(label.size()) * 4,
                              (rect.y + rect.h + caption / 2) / font - 4, label.c_str()));
  }
  check(SDL_RenderPresent(r));
}

SDL_Rect Sheet::tile(int index) const {
  return {gap + (index % columns_) * cell_ + (cell_ - gap - tile_width_) / 2,
          gap + (index / columns_) * (tile_height_ + caption), tile_width_, tile_height_};
}

bool Sheet::wants(std::int64_t index) const {
  return next_ < frames_.size() && frames_[next_] == index;
}

void Sheet::capture(const void *pixels, int pitch) {
  // SDL wraps caller storage without copying it. Blitting only reads this view.
  Surface input(SDL_CreateSurfaceFrom(width_, height_, SDL_PIXELFORMAT_XRGB8888,
                                      const_cast<void *>(pixels), pitch), SDL_DestroySurface);
  check(bool(input));
  const auto rect = tile(int(next_));
  check(SDL_BlitSurfaceScaled(input.get(), nullptr, surface_.get(), &rect, SDL_SCALEMODE_LINEAR));
  ++next_;
}

Sheet::Surface Sheet::finish() {
  if (next_ != frames_.size()) throw std::runtime_error("incomplete preview sheet");
  return std::move(surface_);
}
}
