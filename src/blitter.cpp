/*  FreeJ - blitter layer component
 *
 *  (c) Copyright 2004-2009 Denis Roio aka jaromil <jaromil@dyne.org>
 *
 * This source code is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Public License as published 
 * by the Free Software Foundation; either version 3 of the License,
 * or (at your option) any later version.
 *
 * This source code is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * Please refer to the GNU Public License for more details.
 *
 * You should have received a copy of the GNU Public License along with
 * this source code; if not, write to:
 * Free Software Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 */


#include <cstdio>
#include <mixer.h>

#include <layer.h>
#include <blitter.h>
#include <linklist.h>
#ifdef FREEJ_SHOW_TESTING
#include "gpu/cpu_replay.h"
#endif
#include "engine/frame_diagnostics.h"


#include <config.h>





Blit::Blit() :Entry() {
  sprintf(desc,"none");

  value = 0.0;

  fun = NULL;
  sdl_fun = nullptr;
  type = NONE;
  past_frame = NULL;

}

Blit::~Blit() {
  // clean up all parameters
  Parameter *par;
  par = parameters.begin();
  while(par) {
    par->rem();
    delete par;
    par = parameters.begin();
  }
}

Blitter::Blitter() : screen(nullptr), default_blit(nullptr), geo(nullptr) {}

Blitter::~Blitter() {

  Blit *b = blitlist.begin();
  while(b) {
    b->rem();
    delete(b);
    b = blitlist.begin();
  }

}



void Blitter::crop(Layer *layer, ViewPort *screen, Geometry *transformed)
{
  auto *source = transformed ? transformed : &layer->geo;
  crop_at(layer, screen, source, layer->geo.x - (int(source->w) - layer->geo.w) / 2,
          layer->geo.y - (int(source->h) - layer->geo.h) / 2);
}

void Blitter::set_placement(std::optional<SDL_Rect> box, LayoutFit fit, Uint8 opacity) {
  placement_ = box;
  fit_ = fit;
  opacity_ = box ? opacity : 255;
  geo = nullptr; // Recompute ordinary cropping when a slot is released.
  if (!box) placed_surface_.reset();
}

bool Blitter::prepare_frame(Layer *layer, ViewPort *viewport, Geometry *transformed, void *&pixels) {
  Geometry *source = transformed ? transformed : &layer->geo;
  if (!placement_) {
    if (layer->need_crop || geo != source) crop(layer, viewport, transformed);
    return true;
  }
  SDL_Rect destination = *placement_;
  SDL_Rect crop{0, 0, source->w, source->h};
  if (!opacity_ || !destination.w || !destination.h || !crop.w || !crop.h) {
    layer->current_blit->lay_height = 0;
    return true;
  }
  freej_mixer::Placed placed{};
  if (!freej_mixer::place({pixels, source->w, source->h, source->bytewidth}, destination,
                          fit_, placed_surface_, placed)) return false;
  if (placed.frame.pixels == pixels) {
    crop_at(layer, viewport, source, placed.destination.x, placed.destination.y);
    return true;
  }
  placed_geometry_.init(placed.frame.width, placed.frame.height, 32);
  placed_geometry_.bytewidth = placed.frame.pitch;
  pixels = placed.frame.pixels;
  crop_at(layer, viewport, &placed_geometry_, placed.destination.x, placed.destination.y);
  return true;
}

void Blitter::crop_at(Layer *layer, ViewPort *screen, Geometry *source, int x, int y) {
  auto &blit = *layer->current_blit;
  geo = source;
  const auto visible = freej_mixer::clip(geo->w, geo->h, screen->geo.w, screen->geo.h, x, y);
  const int left = visible.destination.x, top = visible.destination.y;
  const int width = visible.destination.w, height = visible.destination.h;
  layer->need_crop = false;
  layer->hidden = width == 0 || height == 0;
  blit.lay_height = layer->hidden ? 0 : height;
  if (layer->hidden)
    return;

  const int src_x = visible.source.x;
  const int src_y = visible.source.y;
  if (blit.type == Blit::SDL) {
    blit.sdl_rect = {src_x, src_y, width, height};
    blit.sdl_destination = {left, top, width, height};
  } else {
    const int source_stride = geo->bytewidth / sizeof(uint32_t);
    blit.lay_bytepitch = width * sizeof(uint32_t);
    blit.lay_stride = source_stride;
    blit.scr_stride = screen->geo.w;
    blit.lay_offset = src_y * source_stride + src_x;
    blit.scr_offset = top * screen->geo.w + left;
  }
}

void Blitter::draw_linear(Blit &blit, void *pixels, void *target) {
  freej_engine::observation::Phase blending(freej_engine::observation::Stage::blend);
#ifdef FREEJ_SHOW_TESTING
  freej_gpu::CpuReplay::Measure timing(freej_gpu::CpuReplay::blend);
#endif
  auto *out = static_cast<uint32_t *>(target) + blit.scr_offset;
  auto *in = static_cast<uint32_t *>(pixels) + blit.lay_offset;
  freej_mixer::draw_rows(in, out, blit.lay_bytepitch, blit.lay_height, blit.lay_stride, blit.scr_stride,
      [](void *source, void *destination, int bytes, void *context) {
        auto &operation = *static_cast<Blit *>(context);
        operation.fun(source, destination, bytes, &operation.parameters);
      }, &blit, opacity_, previous_);
}

const char *Blitter::draw_sdl(Blit &blit, void *pixels, SDL_Surface *target) {
  freej_engine::observation::Phase blending(freej_engine::observation::Stage::blend);
#ifdef FREEJ_SHOW_TESTING
  freej_gpu::CpuReplay::Measure timing(freej_gpu::CpuReplay::blend);
#endif
  struct Context { Blit *blit; Geometry *geometry; } context{&blit, geo};
  return freej_mixer::draw_surface(pixels, blit.sdl_rect, target, blit.sdl_destination,
      [](void *source, SDL_Rect *from, SDL_Surface *destination, SDL_Rect *to, void *opaque) {
        auto &c = *static_cast<Context *>(opaque);
        return c.blit->sdl_fun(source, from, destination, to, c.geometry, &c.blit->parameters);
      }, &context, opacity_, previous_);
}
