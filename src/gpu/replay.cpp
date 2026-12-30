#include "replay.h"
#include <sdl_screen.h>
#include <cstdlib>
#include <cstring>
#include <stdexcept>
#include <cmath>
#include <algorithm>
#include <limits>
#include "../sdl_pixels.h"
#include "../engine/surface_lock.h"
#include "../engine/plane_access.h"
namespace freej_gpu {
namespace {
struct Raster:Layer {
  freej_engine::FrameLease lease;
  std::vector<std::uint32_t> scratch;
  explicit Raster(const FrozenDraw &draw):lease(draw.cpu_frame?draw.cpu_frame:draw.frame) {
    if(!lease)throw std::runtime_error("GPU live unfreezable CPU source");
    geo=draw.geometry;geo.bytewidth=lease->layout.stride_bytes;
    if(lease->planes && lease->pixels.empty())scratch=lease->planes->rgb();
    else scratch=lease->pixels;
    buffer=scratch.data();opened=active=true;
    rotating=draw.rotating;zooming=draw.zooming;antialias=draw.antialias;
    rotate=draw.angle;zoom_x=draw.zoom_x;zoom_y=draw.zoom_y;bgcolor=draw.background;need_crop=true;
  }
  void *feed()override{throw std::logic_error("GPU live frozen source reevaluation");}
  int start()override{throw std::logic_error("GPU live frozen source start");}
  bool audio_format(int&,int&)const override{return false;}
};
}
freej_engine::FrameLease replay_cpu(const CanvasInput &input,const freej_engine::FrameLease &base) {
  const auto valid_canvas=[&](const freej_engine::FrameLease &frame){
    return frame && frame->layout.width==input.width && frame->layout.height==input.height &&
        frame->layout.stride_bytes==std::size_t(input.width)*4 &&
        frame->pixels.size()==std::size_t(input.width)*input.height;
  };
  if(!input.width || !input.height || input.width>8192 || input.height>8192 ||
     std::uint64_t(input.width)*input.height*4>64*1024*1024 ||
     (base&&!valid_canvas(base)) || (input.picture&&!valid_canvas(input.picture)))
    throw std::runtime_error("GPU live unsupported CPU canvas extent");
  for(const auto &draw:input.draws) {
    const auto &frame=draw.cpu_frame?draw.cpu_frame:draw.frame;
    const bool deferred=frame && frame->planes && frame->pixels.empty();
    const bool payload=frame && (deferred ?
      frame->layout.format==freej_engine::FrameFormat::rgba32 && frame->planes->valid() &&
        frame->planes->visible_width()==frame->layout.width && frame->planes->visible_height()==frame->layout.height :
      frame->pixels.size()==std::size_t(draw.geometry.w)*draw.geometry.h);
    if(!frame || frame->layout.width!=draw.geometry.w || frame->layout.height!=draw.geometry.h ||
       frame->layout.stride_bytes!=std::size_t(draw.geometry.w)*4 ||
       !payload || std::uint64_t(draw.geometry.w)*draw.geometry.h>64*1024*1024/4 ||
       (!draw.raster_placement && (!std::isfinite(draw.angle) || !std::isfinite(draw.zoom_x) || !std::isfinite(draw.zoom_y))) ||
       (draw.blit_type==Blit::LINEAR&&!draw.cpu_fun) || (draw.blit_type==Blit::SDL&&!draw.cpu_sdl_fun) ||
       (draw.blit_type!=Blit::LINEAR&&draw.blit_type!=Blit::SDL&&draw.blit_type!=Blit::NONE))
      throw std::runtime_error("GPU live unsupported CPU replay input");
    if(draw.raster_placement && !draw.raster_placement->valid())
      throw std::runtime_error("GPU live unsupported SVG raster placement");
    if(!draw.raster_placement && (draw.rotating || draw.zooming)) {
      // Conservative bounding rectangle, including SDL_gfx rounding margin.
      const auto w=std::abs(static_cast<long double>(draw.zoom_x))*draw.geometry.w;
      const auto h=std::abs(static_cast<long double>(draw.rotating?draw.zoom_x:draw.zoom_y))*draw.geometry.h;
      const auto bound=draw.rotating?w+h+4:std::max(w,h)+4;
      if(bound>8192 || (draw.rotating?bound*bound:(w+4)*(h+4))>64*1024*1024/4)
        throw std::runtime_error("GPU live unsupported CPU transform extent");
    }
    if(!draw.raster_placement && draw.placement.enabled && (draw.placement.width<0 || draw.placement.height<0 ||
       draw.placement.width>8192 || draw.placement.height>8192 ||
       std::uint64_t(draw.placement.width)*draw.placement.height*4>64*1024*1024 ||
       draw.placement.fit<0 || draw.placement.fit>2 ||
       std::abs(std::int64_t(draw.placement.x))>std::numeric_limits<int>::max()-8192 ||
       std::abs(std::int64_t(draw.placement.y))>std::numeric_limits<int>::max()-8192))
      throw std::runtime_error("GPU live unsupported CPU layout extent");
  }
  if(input.draws.size()>256) {
    // Validate the entire frozen stack first, then carry each bounded batch's
    // owned pixels forward. Every contribution draws once; no source is fed.
    // GPU admission and the aggregate raw-snapshot budget remain unchanged.
    auto accumulated=base;
    for(std::size_t first=0;first<input.draws.size();first+=256) {
      const auto end=std::min(first+256,input.draws.size());
      CanvasInput batch;batch.width=input.width;batch.height=input.height;
      batch.clear=first==0 && input.clear;batch.timestamp=input.timestamp;
      if(end==input.draws.size())batch.picture=input.picture;
      batch.draws.assign(input.draws.begin()+first,input.draws.begin()+end);
      accumulated=replay_cpu(batch,accumulated);
    }
    return accumulated;
  }
  SdlScreen cpu(true);
  cpu.geo.init(input.width,input.height,32);
  cpu.sdl_screen=SDL_CreateSurface(input.width,input.height,freej_pixel_format());
  if(!cpu.sdl_screen)throw std::runtime_error("GPU live CPU canvas allocation");
  SDL_SetSurfaceBlendMode(cpu.sdl_screen,SDL_BLENDMODE_NONE);
  if(base && base->layout.width==input.width && base->layout.height==input.height)
    std::memcpy(cpu.sdl_screen->pixels,base->pixels.data(),std::size_t(input.width)*input.height*4);
  else cpu.clear();
  for(const auto &draw:input.draws) {
    auto owned=std::make_unique<Raster>(draw);auto *layer=owned.get();
    layer->blitter=new Blitter();
    freej_engine::FrameAccess::set_svg_placement(*layer, draw.raster_placement);
    setup_linear_blits(layer->blitter);setup_sdl_blits(layer->blitter);
    struct Release {Raster &layer;~Release(){delete layer.blitter;layer.blitter=nullptr;layer.current_blit=nullptr;}} release{*layer};
    auto *blit=static_cast<Blit*>(layer->blitter->blitlist.search(draw.blit_name.c_str()));
    if(!blit) {
      blit=new Blit();blit->set_name(draw.blit_name.c_str());layer->blitter->blitlist.append(blit);
    }
    layer->current_blit=blit;
    blit->type=static_cast<Blit::BlitType>(draw.blit_type);blit->fun=draw.cpu_fun;
    blit->sdl_fun=draw.cpu_sdl_fun;blit->value=draw.blit_value;
    while(auto *p=blit->parameters.begin()){p->rem();delete p;}
    for(const auto &f:draw.parameters) {
      auto *p=new Parameter(static_cast<Parameter::Type>(f.type));p->set_name(f.name.c_str());
      const auto assign=[&](void *&value,const std::vector<unsigned char>&bytes) {
        free(value);value=nullptr;
        if(!bytes.empty()){value=malloc(bytes.size());if(!value)throw std::bad_alloc();std::memcpy(value,bytes.data(),bytes.size());}
      };
      try{assign(p->value,f.value);assign(p->min_value,f.minimum);assign(p->max_value,f.maximum);}
      catch(...){delete p;throw;}
      p->value_size=f.value.size();p->multiplier=f.multiplier;blit->parameters.append(p);
    }
    if(draw.placement.enabled)layer->blitter->set_placement(
        SDL_Rect{draw.placement.x,draw.placement.y,draw.placement.width,draw.placement.height},
        static_cast<LayoutFit>(draw.placement.fit),draw.placement.opacity);
    const freej_engine::SurfaceLock display(cpu);
    if(!display)throw std::runtime_error("GPU live CPU replay surface lock");
    cpu.blit(layer);
  }
  if(input.picture)std::memcpy(cpu.sdl_screen->pixels,input.picture->pixels.data(),std::size_t(input.width)*input.height*4);
  freej_engine::FrameStore store;
  auto frame=store.prepare(cpu.sdl_screen->pixels,{input.width,input.height,std::size_t(cpu.sdl_screen->pitch),freej_engine::FrameFormat::rgba32});
  store.publish(frame);frame->timestamp=input.timestamp;
  return store.acquire();
}
}
