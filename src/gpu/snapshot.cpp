#include "snapshot.h"
#include "../engine/plane_access.h"
#include <blitter.h>
#include <layer.h>
#include <screen.h>
#include <limits>
#include <mutex>

namespace freej_engine {
FramePlacement FrameAccess::placement(const Blitter &blitter) {
  FramePlacement result;
  result.enabled = bool(blitter.placement_);
  if (blitter.placement_) {
    result.x = blitter.placement_->x;
    result.y = blitter.placement_->y;
    result.width = blitter.placement_->w;
    result.height = blitter.placement_->h;
  }
  result.fit = static_cast<int>(blitter.fit_);
  result.opacity = blitter.opacity_;
  return result;
}
}

namespace freej_gpu {

std::vector<FrozenDraw> freeze_layers(ViewPort &viewport, std::uint64_t epoch,bool cpu_snapshot) {
  std::vector<FrozenDraw> result;
  std::uint64_t cpu_copy_bytes=0;
  std::lock_guard<Linklist<Layer>> list_lock(viewport.layers);
  for (auto *layer = viewport.layers.end(); layer; layer = static_cast<Layer *>(layer->prev)) {
    std::lock_guard<Layer> layer_lock(*layer);
    const auto frame = freej_engine::FrameAccess::raw_layer(*layer);
    if (!layer->active || !layer->opened || (!layer->buffer && !(frame && frame->planes))) continue;
    FrozenDraw draw;
    draw.geometry = layer->geo;
    draw.transformed_geometry = layer->geo_rotozoom;
    draw.hidden = layer->hidden;
    draw.antialias = layer->antialias;
    draw.zooming = layer->zooming;
    draw.rotating = layer->rotating;
    {std::lock_guard<Linklist<FilterInstance>> filters_lock(layer->filters);
      draw.filtered=bool(layer->filters.len());}
    draw.angle = layer->rotate;
    draw.zoom_x = layer->zoom_x;
    draw.zoom_y = layer->zoom_y;
    draw.background = layer->bgcolor;
    if (layer->blitter) draw.placement = freej_engine::FrameAccess::placement(*layer->blitter);
    draw.raster_placement = freej_engine::FrameAccess::svg_placement(*layer);
    if (auto *blit = layer->current_blit) {
      draw.cpu_fun=blit->fun;draw.cpu_sdl_fun=blit->sdl_fun;
      if(cpu_snapshot && !draw.raster_placement &&
          (std::string(blit->name)=="SDL" || std::string(blit->name)=="ALPHA" || std::string(blit->name)=="SRCALPHA")) {
        static Blitter builtins;
        static const bool initialized=[] {setup_linear_blits(&builtins);setup_sdl_blits(&builtins);return true;}();
        (void)initialized;
        auto *known=static_cast<Blit*>(builtins.blitlist.search(blit->name));
        if(!known || known->type!=blit->type || known->fun!=blit->fun || known->sdl_fun!=blit->sdl_fun)
          draw.cpu_reason="custom-blit";
      }
      draw.blit_name = blit->name;
      draw.blit_type = blit->type;
      draw.blit_value = blit->value;
      draw.screen_stride = blit->scr_stride;
      draw.screen_offset = blit->scr_offset;
      draw.layer_bytepitch = blit->lay_bytepitch;
      draw.layer_stride = blit->lay_stride;
      draw.layer_height = blit->lay_height;
      draw.layer_offset = blit->lay_offset;
      draw.source_rect[0] = blit->sdl_rect.x;
      draw.source_rect[1] = blit->sdl_rect.y;
      draw.source_rect[2] = blit->sdl_rect.w;
      draw.source_rect[3] = blit->sdl_rect.h;
      draw.destination_rect[0] = blit->sdl_destination.x;
      draw.destination_rect[1] = blit->sdl_destination.y;
      draw.destination_rect[2] = blit->sdl_destination.w;
      draw.destination_rect[3] = blit->sdl_destination.h;
      std::lock_guard<Linklist<Parameter>> parameters_lock(blit->parameters);
      for (auto *param = blit->parameters.begin(); param; param = static_cast<Parameter *>(param->next)) {
        FrozenParameter frozen;
        frozen.name = param->name;
        frozen.type = param->type;
        frozen.multiplier = param->multiplier;
        if (param->value && param->value_size) {
          const auto *bytes = static_cast<const unsigned char *>(param->value);
          frozen.value.assign(bytes, bytes + param->value_size);
          if(param->min_value){auto *p=static_cast<const unsigned char*>(param->min_value);frozen.minimum.assign(p,p+param->value_size);}
          if(param->max_value){auto *p=static_cast<const unsigned char*>(param->max_value);frozen.maximum.assign(p,p+param->value_size);}
        }
        draw.parameters.push_back(std::move(frozen));
      }
    } else draw.cpu_reason = "missing-blit";
    if (!frame) draw.cpu_reason = "missing-lease";
    else {
      const auto &layout = frame->layout;
      const bool valid = layout.width && layout.height && frame->source_incarnation &&
          layout.width <= std::numeric_limits<std::size_t>::max() / 4 &&
          layout.stride_bytes == std::size_t(layout.width) * 4 &&
          layout.width <= std::numeric_limits<std::size_t>::max() / layout.height &&
          (frame->pixels.size() == std::size_t(layout.width) * layout.height || (frame->planes && frame->pixels.empty()));
      const bool plane_only=frame->planes && frame->pixels.empty() && !layer->buffer;
      if (!valid || (!plane_only && layer->buffer != frame->pixels.data()) || layer->geo.bpp != 32 ||
          layer->geo.w != layout.width || layer->geo.h != layout.height ||
          layer->geo.bytewidth != layout.stride_bytes)
        draw.cpu_reason = "buffer-lease-mismatch";
      else {
        draw.frame = frame;
        draw.image = {frame->source_incarnation, epoch, frame->generation, layout};
      }
    }
    if(cpu_snapshot) {
      draw.cpu_frame=draw.frame;
      const auto address=reinterpret_cast<std::uintptr_t>(layer->buffer);
      const auto frame_begin=frame?reinterpret_cast<std::uintptr_t>(frame->pixels.data()):0;
      const auto frame_end=frame_begin+(frame?frame->pixels.size()*sizeof(std::uint32_t):0);
      const bool within_publication=frame && address>=frame_begin && address<frame_end;
      if(!draw.cpu_frame && !within_publication && layer->geo.bpp==32 && layer->geo.w && layer->geo.h &&
         std::uint64_t(layer->geo.w)*layer->geo.h*4<=64*1024*1024 &&
         std::uint64_t(layer->geo.bytewidth)*layer->geo.h<=64*1024*1024 &&
         std::uint64_t(layer->geo.w)*layer->geo.h*4<=64*1024*1024-cpu_copy_bytes &&
         layer->geo.bytewidth>=layer->geo.w*4) {
        freej_engine::FrameStore owned;
        owned.publish(owned.prepare(layer->buffer,
            {layer->geo.w,layer->geo.h,layer->geo.bytewidth,freej_engine::FrameFormat::rgba32}));
        draw.cpu_frame=owned.acquire();
        if(draw.cpu_frame)cpu_copy_bytes+=draw.cpu_frame->pixels.size()*sizeof(std::uint32_t);
      }
    }
    result.push_back(std::move(draw));
  }
  return result;
}
}
