/*  FreeJ
 *  (c) Copyright 2005 Silvano Galliani aka kysucix <kysucix@dyne.org>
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
 */

/**
   @file image_layer.h
   @brief FreeJ Layer class to show images (SDL_image)
*/


#include <SDL3_image/SDL_image.h>
#include <context.h>
#include <blitter.h>

#include <jutils.h>
#include <image_layer.h>
#include <config.h>

#include <jsparser_data.h>
#include <factory.h>
#include "sdl_pixels.h"
#include "image_analysis_js.h"
#include "engine/still_filter_cache.h"
#include <frei0r_freej.h>
#include <limits>
#include <cmath>

// our objects are allowed to be created trough the factory engine
FACTORY_REGISTER_INSTANTIATOR(Layer, ImageLayer, ImageLayer, sdl);

ImageLayer::ImageLayer()
  :Layer() {
  frames_->still_cache_.reset(new(std::nothrow) freej_engine::StillFilterCache);

  surf = NULL;
  image = NULL;
  black_image = NULL;

  set_name("IMG");
  is_native_sdl_surface = true;
  jsclass = &image_layer_class;

  opened = false;
}

ImageLayer::~ImageLayer() {
  func("%u:%s:%s (%p)",__LINE__,__FILE__,__FUNCTION__, this);
  ImageLayer::close();
}

bool ImageLayer::open(const char *file) {
  using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;
  Surface input(IMG_Load(file), SDL_DestroySurface);
  if (!input) {
    error("ImageLayer::open() error opening %s: %s", file, SDL_GetError());
    return false;
  }

  return set_surface(input.get(), file);
}

bool ImageLayer::set_surface(SDL_Surface *source, const char *file) {
  using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;
  Surface converted(SDL_ConvertSurface(source, freej_pixel_format()), SDL_DestroySurface);
  if (!converted) {
    error("ImageLayer::open() could not convert %s: %s", file, SDL_GetError());
    return false;
  }
  Geometry layout;
  layout.init(converted->w, converted->h, 32);
  std::unique_ptr<void, decltype(&free)> black(calloc(1, layout.bytesize), free);
  if (!black)
    return false;

  const bool restart = is_running();
  close();
  std::lock_guard<Layer> lock(*this);
  surf = converted.release();
  black_image = black.release();
  geo.init(layout.w, layout.h, 32);
  need_crop = true;
  opened = true;
  frames_->source_exposed_=false;
  set_filename(file);
  notice("ImageLayer opened %s :: w[%u] h[%u] (%u bytes)",
         file, geo.w, geo.h, geo.bytesize);
  return !restart || start() == 0;
}

freej_image::Image ImageLayer::snapshot() {
  std::lock_guard<Layer> lock(*this);
  return freej_image::snapshot(surf);
}

void *ImageLayer::feed() {
  // The native API exposes writable pixels. Permanently revoke immutability
  // for this source generation before returning that alias to an embedding.
  frames_->source_exposed_=true;
  invalidate_still();
  return ( (surf) ? surf->pixels : NULL );
}

void *ImageLayer::private_source() {return surf ? surf->pixels : nullptr;}

void ImageLayer::invalidate_still() {if(frames_->still_cache_)frames_->still_cache_->invalidate();}

std::shared_ptr<freej_engine::Frame> ImageLayer::prepare_still(void *source,freej_engine::FrameLayout layout,
                                                           freej_engine::FrameStore &frames,double seconds) {
#ifdef WITH_FREI0R
  const auto ordinary=[&]() {invalidate_still();return std::shared_ptr<freej_engine::Frame>{};};
  if(!frames_->still_cache_ || frames_->source_exposed_ || !surf || source!=surf->pixels ||
     !frames_->source_revision_ || !std::isfinite(seconds) ||
     layout.width!=unsigned(surf->w) || layout.height!=unsigned(surf->h) ||
     layout.stride_bytes!=std::size_t(surf->pitch) || layout.stride_bytes!=layout.width*4 ||
     layout.width<8 || layout.height<8 || layout.width>2048 || layout.height>2048 ||
     layout.width%8 || layout.height%8 || filters.len()!=1)return ordinary();
  auto *filter=filters.begin();
  if(!filter)return ordinary();
  // Reset/resize and checked controls use this same lock. Read the instance
  // revision and ABI buffers only after acquiring it, as ordinary filtering does.
  std::lock_guard<Linklist<Parameter>> lock(filter->parameters);
  auto *effect=dynamic_cast<Freior *>(filter->proto);
  if(typeid(*filter)!=typeid(FilterInstance) || !effect || typeid(*effect)!=typeid(Freior) ||
     !filter->active || !filter->core || !filter->outframe || !effect->still_revision(filter) ||
     filter->frame_width_!=layout.width || filter->frame_height_!=layout.height ||
     filter->parameters.len()!=0 || effect->info.num_params!=0 ||
     effect->audited_still_effect()==Freior::StillEffect::none)return ordinary();
  freej_engine::StillFilterCache::Key key{source,filter,effect,filter->core,filter->outframe,
    frames_->source_revision_,effect->still_revision(filter),layout.width,layout.height,unsigned(surf->format),
    layout.stride_bytes,1,0,filter->active,unsigned(layout.format)};
  return frames_->still_cache_->prepare(key,layout,frames,[&] {return filter->process_still_at(seconds,source);});
#else
  return {};
#endif
}

void ImageLayer::close() {
  func("ImageLayer::close()");
  stop();
  std::lock_guard<Layer> lock(*this);
  clear_frame();
  if(frames_->source_revision_==std::numeric_limits<std::uint64_t>::max())frames_->source_revision_=0;
  else if(frames_->source_revision_)++frames_->source_revision_;
  SDL_DestroySurface(image);
  SDL_DestroySurface(surf);
  free(black_image);
  image = surf = nullptr;
  black_image = nullptr;
  opened = false;
  tmpImage = NULL;
}
