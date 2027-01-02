#pragma once

#include <SDL3/SDL.h>
#include <layout_fit.h>
#include "../engine/live_effect.h"
#include <cstdint>
#include <memory>
#include <span>
#include <vector>

// CPU composition only: no Layer, script, device or window dependency.
namespace freej_mixer {
using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;
struct Frame {
  void *pixels;
  int width, height, pitch;
};
struct Visible { SDL_Rect source, destination; };
struct Placed { Frame frame; SDL_Rect destination; };
SDL_PixelFormat pixel_format(bool alpha = true);
Visible clip(int source_width, int source_height, int target_width, int target_height, int x, int y);
bool place(Frame source, SDL_Rect destination, LayoutFit fit, Surface &scratch, Placed &result);

using RowDraw = void (*)(void *, void *, int, void *);
using SurfaceDraw = const char *(*)(void *, SDL_Rect *, SDL_Surface *, SDL_Rect *, void *);
void draw_rows(void *source, void *target, int bytes, int height, int source_stride,
               int target_stride, RowDraw draw, void *context, Uint8 opacity,
               std::vector<uint32_t> &previous);
const char *draw_surface(void *pixels, SDL_Rect source, SDL_Surface *target,
                         SDL_Rect destination, SurfaceDraw draw, void *context,
                         Uint8 opacity, std::vector<uint32_t> &previous);
const char *blit_pixels(Frame frame, SDL_Rect *source, SDL_Surface *target,
                        SDL_Rect *destination, bool source_alpha, bool blend, Uint8 alpha);
void negate(void *source, void *target, int bytes);

enum class Operation { sdl, rgb, source_alpha, negative, alpha };
struct Draw {
  Frame frame;
  SDL_Rect destination;
  LayoutFit fit = LayoutFit::contain;
  Uint8 opacity = 255;
  Operation operation = Operation::sdl;
  Uint8 alpha = 255; // Surface alpha for Operation::alpha; ignored for source alpha.
  std::vector<freej_engine::LiveEffect> effects{};
};

// Retains bounded opacity strips and the most recent scaled frame. Inputs are
// borrowed for the call; draws execute in declared bottom-to-top order.
class Renderer {
public:
  /// Returned pixels are borrowed until the next effect or render.
  Frame apply_effect(Frame, const freej_engine::LiveEffect &);
  const char *render(SDL_Surface *target, std::span<const Draw> draws);
private:
  Surface scaled_{nullptr, SDL_DestroySurface};
  std::vector<uint32_t> previous_, packed_, filtered_, mask_;
};
}
