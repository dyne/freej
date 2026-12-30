/*  FreeJ
 *  (c) Copyright 2001 Denis Roio aka jaromil <jaromil@dyne.org>
 *
 * This source code is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Public License as published 
 * by the Free Software Foundation; either version 2 of the License,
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
 * "$Id$"
 *
 */

#include <config.h>

#include <stdlib.h>
#include <string.h>
#include <memory>

#include <layer.h>
#include <blitter.h>
#include <linklist.h>
#include <sdl_screen.h>
#include "engine/frame_diagnostics.h"

#include <SDL_imageFilter.h>
#include <SDL_rotozoom.h>

#include <jutils.h>
#include "sdl_pixels.h"
#include "sdl_video_thread.h"
#include "engine/frame_storage.h"
#include "engine/plane_access.h"
#include "engine/live_viewport.h"
#ifdef FREEJ_SHOW_TESTING
#include "gpu/cpu_replay.h"
#endif

// our objects are allowed to be created trough the factory engine
FACTORY_REGISTER_INSTANTIATOR(ViewPort, SdlScreen, Screen, sdl);

SdlScreen::SdlScreen() : SdlScreen(false) {}

SdlScreen::SdlScreen(bool offscreen)
  : ViewPort(), sdl_screen(nullptr), window(nullptr), offscreen_(offscreen), switch_fullscreen(false) {
  set_name("SDL");
}

SdlScreen::~SdlScreen() {
  if (offscreen_) {
    SDL_DestroySurface(sdl_screen);
    return;
  }
  on_sdl_video_thread([&] {
    freej_engine::live_viewport(*this,freej_engine::LiveViewportOp::detach);
    SDL_DestroySurface(sdl_screen);
    if (window) {
      SDL_DestroyWindow(window);
      SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK);
    }
  });
}

bool SdlScreen::_init() {
  if (offscreen_) {
    sdl_screen = SDL_CreateSurface(geo.w, geo.h, freej_pixel_format());
    if (!sdl_screen) return false;
    SDL_SetSurfaceBlendMode(sdl_screen, SDL_BLENDMODE_NONE);
    clear();
    return true;
  }
  bool initialized_window = false;
  on_sdl_video_thread([&] {
    SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0");
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK)) {
      error("Can't initialize SDL viewport '%s' (%ux%u): %s", name, geo.w, geo.h, SDL_GetError());
      return;
    }

    sdl_screen = SDL_CreateSurface(geo.w, geo.h, freej_pixel_format());
    if (sdl_screen)
      window = SDL_CreateWindow(PACKAGE " " VERSION, geo.w, geo.h, 0);
    if (!window) {
      error("Can't create SDL viewport '%s' (%ux%u): %s", name, geo.w, geo.h, SDL_GetError());
      SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK);
      return;
    }

    SDL_SetSurfaceBlendMode(sdl_screen, SDL_BLENDMODE_NONE);
    try {
      freej_engine::LiveAttachV1 attachment{window,freej_engine::picture_state(*this)};
      freej_engine::live_viewport(*this,freej_engine::LiveViewportOp::attach,&attachment);
    } catch (const std::exception &failure) {
      error("Can't initialize GPU viewport: %s",failure.what());
      SDL_DestroyWindow(window);window=nullptr;
      SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_JOYSTICK);
      return;
    }
    notice("SDL Viewport is %s %ix%i %ibpp", SDL_GetCurrentVideoDriver(),
           geo.w, geo.h, geo.bpp);
    if (SDL_imageFilterMMXdetect())
      act("SDL using MMX accelerated blit");
    initialized_window = true;
  });
  return initialized_window;
}

void SdlScreen::setup_blits(Layer *lay) {

  Blitter *b = new Blitter();

  setup_linear_blits(b);

  setup_sdl_blits(b);

  lay->blitter = b;

  lay->set_blit("SDL"); // default
}

void SdlScreen::blit(Layer *layer) {
  const auto materialized=freej_engine::FrameAccess::layer(*layer);
#ifdef FREEJ_SHOW_TESTING
  freej_gpu::CpuReplay::Measure placement(freej_gpu::CpuReplay::placement);
#endif
  if (const auto &placement = freej_engine::FrameAccess::svg_placement(*layer)) {
    const auto &p = *placement;
    const auto bounds = p.visible(sdl_screen->w, sdl_screen->h);
    const auto *source = static_cast<const std::uint32_t *>(layer->buffer);
    auto *destination = static_cast<std::uint32_t *>(sdl_screen->pixels);
    const auto dstStride = sdl_screen->pitch / sizeof(*destination);
    const auto srcStride = layer->geo.bytewidth / sizeof(*source);
    for (int y = bounds.top; y < bounds.bottom; ++y) {
      for (int x = bounds.left; x < bounds.right; ++x) {
        const auto texel = p.source(x, y, layer->geo.w, layer->geo.h);
        freej_pixels::straight_over(destination[y * dstStride + x], p.modulate(source[texel.y * srcStride + texel.x]));
      }
    }
    return;
  }
  auto *blit = layer->current_blit;
  if (!blit)
    return;

  void *pixels = layer->buffer;
  Geometry *transformed = nullptr;
  auto &cache = layer->blitter->transform_;
  auto &drawing = layer->blitter->drawing_failure_;
  const auto report = [&](const char *operation) {
    if (drawing.first()) {
      const char *detail = SDL_GetError();
      error("Layer '%s' (%ux%u, %s) on viewport '%s' (%ux%u): %s failed: %s",
            layer->name, layer->geo.w, layer->geo.h, blit->name, name, geo.w, geo.h,
            operation, *detail ? detail : "SDL provided no detail");
    }
  };
  if (layer->rotating || layer->zooming) {
    const auto frame = freej_engine::FrameAccess::layer(*layer);
    const auto generation = frame && frame->pixels.data() == pixels ? frame->generation : 0;
    const auto angle = layer->rotating ? layer->rotate : 0;
    const auto zoom_x = layer->zoom_x;
    const auto zoom_y = layer->rotating ? zoom_x : layer->zoom_y;
    if (!cache.surface || !generation || cache.generation != generation ||
        cache.angle != angle || cache.zoom_x != zoom_x || cache.zoom_y != zoom_y ||
        cache.antialias != layer->antialias) {
      // A new transform can be as large as the viewport. Release the
      // previous pixels before allocating the replacement.
      cache.surface.reset();
      std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> source(
          SDL_CreateSurfaceFrom(layer->geo.w, layer->geo.h, freej_pixel_format(),
                                pixels, layer->geo.bytewidth), SDL_DestroySurface);
      if (!source) {
        report("wrap transform source");
        return;
      }
      SDL_ClearError();
      cache.surface.reset(layer->rotating
          ? rotozoomSurface(source.get(), angle, zoom_x, layer->antialias)
          : zoomSurface(source.get(), zoom_x, zoom_y, layer->antialias));
      if (!cache.surface) {
        report(layer->rotating ? "rotate layer" : "scale layer");
        return;
      }
      cache.generation = generation;
      cache.angle = angle;
      cache.zoom_x = zoom_x;
      cache.zoom_y = zoom_y;
      cache.antialias = layer->antialias;
    }
    const auto *surface = cache.surface.get();
    transformed = &layer->geo_rotozoom;
    if (transformed->w != surface->w || transformed->h != surface->h ||
        transformed->bytewidth != surface->pitch) {
      transformed->init(surface->w, surface->h, 32);
      transformed->bytewidth = surface->pitch;
      layer->need_crop = true;
    }
    pixels = surface->pixels;
  } else {
    cache.surface.reset();
  }
  if (!layer->blitter->prepare_frame(layer, this, transformed, pixels)) {
    report("fit live layer to layout box");
    return;
  }
  if (!blit->lay_height)
    return;

#ifdef FREEJ_SHOW_TESTING
  placement.finish();
#endif
  if (blit->type == Blit::LINEAR && blit->fun) {
    layer->blitter->draw_linear(*blit, pixels, get_surface());
  } else if (blit->type == Blit::SDL && blit->sdl_fun) {
    if (const char *operation = layer->blitter->draw_sdl(*blit, pixels, sdl_screen)) {
      report(operation);
      return;
    }
  }
  drawing.recovered("Drawing layer", layer->name);
}

void SdlScreen::resize(int resize_w, int resize_h) {
  if (offscreen_) return;
  on_sdl_video_thread([&] {
    auto *surface = SDL_CreateSurface(resize_w, resize_h, freej_pixel_format());
    if (!surface || !SDL_SetWindowSize(window, resize_w, resize_h)) {
      error("Unable to resize viewport '%s' from %ux%u to %dx%d: %s",
            name, geo.w, geo.h, resize_w, resize_h, SDL_GetError());
      SDL_DestroySurface(surface);
      return;
    }
    SDL_SetSurfaceBlendMode(surface, SDL_BLENDMODE_NONE);
    SDL_DestroySurface(sdl_screen);
    sdl_screen = surface;
    geo.init(resize_w, resize_h, 32);
    if(auto picture=freej_engine::picture_state(*this,false))picture->retire({});
    freej_engine::FrameAccess::clear_legacy_picture(*this);
    freej_engine::live_viewport(*this,freej_engine::LiveViewportOp::resize);
  });
}

void *SdlScreen::coords(int x, int y) {
  if (!sdl_screen || x < 0 || y < 0 || x >= sdl_screen->w || y >= sdl_screen->h)
    return nullptr;
  if(!offscreen_ && freej_engine::LiveCpuAccess::needs_expose(*this))freej_engine::live_viewport(*this,freej_engine::LiveViewportOp::expose);
  return static_cast<uint8_t *>(sdl_screen->pixels) + y * sdl_screen->pitch
      + x * sizeof(uint32_t);
}

void SdlScreen::show() {
  if (offscreen_) return;
  if(freej_engine::live_viewport_attached(*this) && !freej_engine::live_cpu_access.empty()) {
    SDL_SetError("GPU presentation while a viewport surface is locked");
    viewport_error(present_failure_,"present GPU canvas");return;
  }
  namespace observation = freej_engine::observation;
  const auto parent = observation::parent;
  on_sdl_video_thread([&] {
    std::optional<observation::Binding> binding;
    if (parent.owner) binding.emplace(parent);
    const auto record_failure=[&](const char *operation) {
      viewport_error(present_failure_,operation);
      try {freej_engine::live_viewport(*this,freej_engine::LiveViewportOp::failure,
                                     const_cast<char*>(SDL_GetError()));}catch(...){}
    };
    try {
    if (switch_fullscreen) {
      const bool full = (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN) != 0;
      if (!SDL_SetWindowFullscreen(window, !full))
        error("unable to switch fullscreen: %s", SDL_GetError());
      switch_fullscreen = false;
    }

    try {
      if (freej_engine::live_viewport(*this,freej_engine::LiveViewportOp::present)) {
        present_failure_.recovered("Presenting viewport",name);
        return;
      }
    } catch (const std::exception &failure) {
      SDL_SetError("%s",failure.what());
      record_failure("present GPU canvas");
      return;
    }
    auto *target = SDL_GetWindowSurface(window);
    if (!target) {
      record_failure("get window surface");
      return;
    }
    {
      observation::Phase copying(observation::Stage::transfer);
      if (!SDL_BlitSurfaceScaled(sdl_screen, nullptr, target, nullptr, SDL_SCALEMODE_NEAREST)) {
        record_failure("copy frame to window");
        return;
      }
      copying.payload(std::uint64_t(target->w) * target->h * SDL_BYTESPERPIXEL(target->format));
    }
    observation::Phase presenting(observation::Stage::present);
    if (!SDL_UpdateWindowSurface(window))
      record_failure("update window surface");
    else {
      presenting.count(observation::Counter::calls, 1);
      present_failure_.recovered("Presenting viewport", name);
      freej_engine::live_viewport(*this,freej_engine::LiveViewportOp::presented_cpu);
    }
    } catch(const std::exception &failure) {
      SDL_SetError("%s",failure.what());record_failure("present viewport");
    } catch(...) {
      SDL_SetError("unknown native presentation exception");record_failure("present viewport");
    }
  });
}

void SdlScreen::viewport_error(FailureEpisode &episode, const char *operation) {
  if (episode.first())
    error("Viewport '%s' (%ux%u): %s failed: %s", name, geo.w, geo.h,
          operation, SDL_GetError());
}

void *SdlScreen::get_surface() {
  if(!offscreen_ && freej_engine::LiveCpuAccess::needs_expose(*this))freej_engine::live_viewport(*this,freej_engine::LiveViewportOp::expose);
  return sdl_screen ? sdl_screen->pixels : nullptr;
}

void SdlScreen::clear() {
  freej_engine::live_viewport(*this,freej_engine::LiveViewportOp::clear);
  if (!SDL_FillSurfaceRect(sdl_screen, nullptr, 0))
    viewport_error(clear_failure_, "clear frame");
  else
    clear_failure_.recovered("Clearing viewport", name);
}
void SdlScreen::fullscreen() {
  switch_fullscreen = true;
}

bool SdlScreen::lock() {
  if(!offscreen_ && freej_engine::LiveCpuAccess::needs_expose(*this))freej_engine::live_viewport(*this,freej_engine::LiveViewportOp::expose);
  if (SDL_MUSTLOCK(sdl_screen) && !SDL_LockSurface(sdl_screen)) {
    viewport_error(lock_failure_, "lock frame");
    return false;
  }
  lock_failure_.recovered("Locking viewport", name);
  freej_engine::LiveCpuAccess::enter(*this);
  return true;
}

bool SdlScreen::unlock() {
  freej_engine::LiveCpuAccess::leave(*this);
  if (SDL_MUSTLOCK(sdl_screen)) {
    SDL_UnlockSurface(sdl_screen);
  }
  return true;
}

