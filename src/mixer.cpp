#include <mixer.h>
#include "engine/frame_diagnostics.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace freej_mixer {
SDL_PixelFormat pixel_format(bool alpha) {
  return SDL_GetPixelFormatForMasks(32, 0x00ff0000, 0x0000ff00, 0x000000ff,
                                    alpha ? 0xff000000 : 0);
}

Visible clip(int sw, int sh, int tw, int th, int x, int y) {
  const int left = std::max(0, x), top = std::max(0, y);
  const int width = int(std::max<int64_t>(0, std::min<int64_t>(tw, int64_t(x) + sw) - left));
  const int height = int(std::max<int64_t>(0, std::min<int64_t>(th, int64_t(y) + sh) - top));
  if (!width || !height) return {};
  return {{left - x, top - y, width, height}, {left, top, width, height}};
}

bool place(Frame source, SDL_Rect destination, LayoutFit fit, Surface &scratch, Placed &result) {
  SDL_Rect crop{0, 0, source.width, source.height};
  fit_layout_rects(crop, destination, fit);
  if (source.width == destination.w && source.height == destination.h) {
    result = {source, destination};
    return true;
  }
  freej_engine::observation::Phase scaling(freej_engine::observation::Stage::scale);
  if (!scratch || scratch->w != destination.w || scratch->h != destination.h) {
    scratch.reset(SDL_CreateSurface(destination.w, destination.h, pixel_format()));
    scaling.count(freej_engine::observation::Counter::allocations, 1);
    if (!scratch) return false;
  }
  Surface input(SDL_CreateSurfaceFrom(source.width, source.height, pixel_format(),
                                      source.pixels, source.pitch), SDL_DestroySurface);
  if (!input || !SDL_SetSurfaceBlendMode(input.get(), SDL_BLENDMODE_NONE) ||
      !SDL_BlitSurfaceScaled(input.get(), &crop, scratch.get(), nullptr, SDL_SCALEMODE_LINEAR))
    return false;
  result = {{scratch->pixels, scratch->w, scratch->h, scratch->pitch}, destination};
  return true;
}

// Fade the completed operator result, preserving source alpha and rounding.
static void mix_row(uint32_t *target, const uint32_t *previous, int bytes, Uint8 opacity) {
  auto *after = reinterpret_cast<Uint8 *>(target);
  const auto *before = reinterpret_cast<const Uint8 *>(previous);
  for (int i = 0; i < bytes; ++i)
    after[i] = (after[i] * opacity + before[i] * (255 - opacity) + 127) / 255;
}

void draw_rows(void *source, void *target, int bytes, int height, int source_stride,
               int target_stride, RowDraw draw, void *context, Uint8 opacity,
               std::vector<uint32_t> &previous) {
  auto *in = static_cast<uint32_t *>(source), *out = static_cast<uint32_t *>(target);
  const int count = bytes / 4;
  if (opacity != 255) previous.resize(count);
  for (int row = 0; row < height; ++row) {
    auto *dst = out + row * target_stride;
    if (opacity != 255) std::copy_n(dst, count, previous.begin());
    draw(in + row * source_stride, dst, bytes, context);
    if (opacity != 255) mix_row(dst, previous.data(), bytes, opacity);
  }
}

const char *draw_surface(void *pixels, SDL_Rect src, SDL_Surface *target, SDL_Rect dst,
                         SurfaceDraw draw, void *context, Uint8 opacity,
                         std::vector<uint32_t> &previous) {
  if (opacity == 255 || !target) return draw(pixels, &src, target, &dst, context);
  if (dst.w <= 0 || dst.h <= 0) return nullptr;
  const int rows = std::min(dst.h, 32);
  previous.resize(size_t(dst.w) * rows);
  for (int y = 0; y < dst.h; y += rows) {
    SDL_Rect from{src.x, src.y + y, src.w, std::min(rows, dst.h - y)};
    SDL_Rect to{dst.x, dst.y + y, dst.w, from.h};
    auto *first = static_cast<uint32_t *>(target->pixels) + to.y * (target->pitch / 4) + to.x;
    for (int r = 0; r < from.h; ++r)
      std::copy_n(first + r * (target->pitch / 4), dst.w, previous.data() + r * dst.w);
    if (const char *error = draw(pixels, &from, target, &to, context)) return error;
    for (int r = 0; r < from.h; ++r)
      mix_row(first + r * (target->pitch / 4), previous.data() + r * dst.w, dst.w * 4, opacity);
  }
  return nullptr;
}

const char *blit_pixels(Frame frame, SDL_Rect *source, SDL_Surface *target,
                        SDL_Rect *destination, bool source_alpha, bool blend, Uint8 alpha) {
  Surface surface(SDL_CreateSurfaceFrom(frame.width, frame.height, pixel_format(source_alpha),
                                        frame.pixels, frame.pitch), SDL_DestroySurface);
  if (!surface) return "wrap layer pixels";
  if (!SDL_SetSurfaceBlendMode(surface.get(), blend ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE))
    return "set blend mode";
  if (!SDL_SetSurfaceAlphaMod(surface.get(), alpha)) return "set opacity";
  return SDL_BlitSurface(surface.get(), source, target, destination) ? nullptr : "blit layer pixels";
}

void negate(void *source, void *target, int bytes) {
  const auto *in = static_cast<const Uint8 *>(source);
  auto *out = static_cast<Uint8 *>(target);
  for (int i = 0; i < bytes; ++i) out[i] = ~in[i];
}

namespace {
bool valid(Frame f) {
  return f.pixels && f.width > 0 && f.height > 0 && f.width <= std::numeric_limits<int>::max() / 4 &&
         f.pitch >= f.width * 4 && f.pitch % 4 == 0;
}
void copy_row(void *source, void *target, int bytes, void *) { std::memcpy(target, source, bytes); }
void negative_row(void *source, void *target, int bytes, void *) { negate(source, target, bytes); }
struct SurfaceContext { Frame frame; Operation operation; Uint8 alpha; };
const char *surface_draw(void *, SDL_Rect *source, SDL_Surface *target, SDL_Rect *destination, void *context) {
  const auto &c = *static_cast<SurfaceContext *>(context);
  const bool source_alpha = c.operation == Operation::source_alpha;
  return blit_pixels(c.frame, source, target, destination, source_alpha,
                     source_alpha || c.operation == Operation::alpha,
                     c.operation == Operation::alpha ? c.alpha : 255);
}
}

Frame Renderer::apply_effect(Frame source, const freej_engine::LiveEffect &effect) {
  if (!effect) return source;
  if (effect.route==freej_engine::LiveEffect::Route::gpu)
    throw std::runtime_error("required gpu: filter cannot run on the CPU");
  namespace obs = freej_engine::observation;
  obs::Phase filtering(obs::Stage::filter);
  const auto w=source.width, h=source.height;
  if (!valid(source) || !freej_ops::packed_extent(w,h))
    throw std::runtime_error("invalid native effect dimensions");
  const auto count=std::size_t(w)*h;
  auto *pixels=static_cast<const uint32_t *>(source.pixels);
  if (source.pitch!=w*4 || pixels==filtered_.data()) {
    packed_.resize(count);
    for (int y=0;y<h;++y)
      std::memcpy(packed_.data()+y*w,static_cast<const Uint8*>(source.pixels)+std::size_t(y)*source.pitch,w*4);
    pixels=packed_.data();
  }
  filtered_.resize(count);
  if (effect.operation==freej_ops::Operation::sobel)
    freej_ops::exact_filter_pixels(effect.operation,pixels,filtered_.data(),w,h);
  else if (effect.operation==freej_ops::Operation::glow && freej_ops::valid_glow(effect.glow)) {
    mask_.resize(count);
    freej_ops::glow_pixels(pixels,mask_.data(),filtered_.data(),w,h,effect.glow);
  } else throw std::runtime_error("invalid native effect");
  obs::live([](auto &work) { ++work.filters; });
  return {filtered_.data(),w,h,w*4};
}

const char *Renderer::render(SDL_Surface *target, std::span<const Draw> draws) {
  freej_engine::observation::Phase blending(freej_engine::observation::Stage::blend);
  if (!target || target->format != pixel_format() ||
      !valid({target->pixels, target->w, target->h, target->pitch})) return "invalid mixer target";
  for (const auto &draw : draws) {
    if (!valid(draw.frame) || draw.destination.w < 0 || draw.destination.h < 0) return "invalid mixer input";
    if (!draw.opacity || !draw.destination.w || !draw.destination.h) continue;
    Placed placed{};
    auto frame=draw.frame;
    for (const auto &effect : draw.effects) frame=apply_effect(frame,effect);
    if (!place(frame, draw.destination, draw.fit, scaled_, placed)) return "place mixer frame";
    auto visible = clip(placed.frame.width, placed.frame.height, target->w, target->h,
                        placed.destination.x, placed.destination.y);
    if (!visible.destination.w || !visible.destination.h) continue;
    if (draw.operation == Operation::rgb || draw.operation == Operation::negative) {
      auto *source = static_cast<uint32_t *>(placed.frame.pixels) +
                     visible.source.y * (placed.frame.pitch / 4) + visible.source.x;
      auto *destination = static_cast<uint32_t *>(target->pixels) +
                          visible.destination.y * (target->pitch / 4) + visible.destination.x;
      draw_rows(source, destination, visible.source.w * 4, visible.source.h,
                placed.frame.pitch / 4, target->pitch / 4,
                draw.operation == Operation::negative ? negative_row : copy_row, nullptr, draw.opacity, previous_);
    } else {
      SurfaceContext context{placed.frame, draw.operation, draw.alpha};
      if (const char *error = draw_surface(placed.frame.pixels, visible.source, target, visible.destination,
                                           surface_draw, &context, draw.opacity, previous_)) return error;
    }
  }
  return nullptr;
}
}
