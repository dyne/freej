#pragma once

#include "engine/frame_storage.h"
#include "engine/live_effect.h"
#include "svg_raster_placement.h"
#include <geometry.h>
#include <cstdint>
#include <string>
#include <vector>
#include <SDL3/SDL_rect.h>
#include <SDL3/SDL_surface.h>

class ViewPort;
class Parameter;
template<class T> class Linklist;

namespace freej_gpu {

struct ImageKey {
  std::uint64_t incarnation = 0, epoch = 0, generation = 0;
  freej_engine::FrameLayout layout{};
  bool operator==(const ImageKey &other) const {
    return incarnation == other.incarnation && epoch == other.epoch &&
        generation == other.generation && layout.width == other.layout.width &&
        layout.height == other.layout.height && layout.stride_bytes == other.layout.stride_bytes &&
        layout.format == other.layout.format;
  }
};

struct FrozenParameter {
  std::string name;
  int type = 0;
  float multiplier = 1;
  std::vector<unsigned char> value;
  std::vector<unsigned char> minimum,maximum;
};

struct FrozenDraw {
  ImageKey image;
  freej_engine::FrameLease frame;
  freej_engine::FrameLease cpu_frame;
  void (*cpu_fun)(void*,void*,int,Linklist<Parameter>*)=nullptr;
  const char *(*cpu_sdl_fun)(void*,SDL_Rect*,SDL_Surface*,SDL_Rect*,Geometry*,Linklist<Parameter>*)=nullptr;
  Geometry geometry, transformed_geometry;
  freej_engine::FramePlacement placement;
  std::optional<freej_svg::Placement> raster_placement;
  bool hidden = false, antialias = false, zooming = false, rotating = false, filtered = false;
  double angle = 0, zoom_x = 1, zoom_y = 1;
  int background = 0, blit_type = 0;
  std::string blit_name;
  float blit_value = 0;
  std::int32_t screen_stride = 0, layer_bytepitch = 0, layer_stride = 0, layer_height = 0;
  std::uint32_t screen_offset = 0, layer_offset = 0;
  int source_rect[4]{}, destination_rect[4]{};
  std::vector<FrozenParameter> parameters;
  // Empty only when the immutable publication exactly matches the CPU buffer.
  std::string cpu_reason;
  bool retain_upload = false;
  std::vector<freej_engine::LiveEffect> effects{};
};

// Freeze only: no dispatch, driver calls, surface locks, or source advancement.
// The returned values own everything they need, including parameter bytes.
std::vector<FrozenDraw> freeze_layers(ViewPort &viewport, std::uint64_t epoch,bool cpu_snapshot=false);

}
