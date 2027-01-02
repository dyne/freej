#include "placement.h"
#include "shader_registry.h"
#include "placement_pipeline.h"
#include <layout_fit.h>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <mixer.h>
#include <parameter.h>
#include <blitter.h>
#ifndef FREEJ_WINDOWS_SHOW_HOST
#include "../../lib/sdl_gfx/SDL_imageFilter.h"
#endif

namespace freej_gpu {
namespace {
struct LinearMode {
  const char *name;
  int operation;
  const char *channels;
  const char *parameter;
  const char *arithmetic;
};
// Operation IDs are the private shader contract. MEAN's registered production
// callback is schiffler_add; preserving that alias is intentional.
constexpr LinearMode linear_modes[]={
  {"ADD",3,"RGBA",nullptr,"min(source+destination,255)"},
  {"SUB",4,"RGBA",nullptr,"max(source-destination,0)"},
  {"MEAN",3,"RGBA",nullptr,"ADD alias"},
  {"ABSDIFF",6,"RGBA",nullptr,"abs(source-destination)"},
  {"MULT",7,"RGBA",nullptr,"min(source*destination,255)"},
  {"REDMASK",8,"RGBA","bit threshold: first float, unsigned byte [0,255]",
    "destination red |= source red; each byte >= threshold ? 255 : 0"}
};
const LinearMode *linear_mode(const std::string &name) {
  for(const auto &mode:linear_modes)if(name==mode.name)return &mode;
  return nullptr;
}
// Bind admission to the actual registered function, not a caller-controlled
// name. Builds with different historical SIMD arithmetic remain on CPU.
bool qualified_linear(const LinearMode &mode,blit_f *callback) {
#ifdef FREEJ_WINDOWS_SHOW_HOST
  // The standalone mixer has no registered legacy linear callbacks.
  (void)mode;
  (void)callback;
  return false;
#else
  if(SDL_imageFilterMMXdetect())return false;
  static const auto profiles=[] {
    std::array<blit_f*,6> result{};Blitter builtins;setup_linear_blits(&builtins);
    for(unsigned m=0;m<result.size();++m) {
      const auto &mode=linear_modes[m];auto *blit=static_cast<Blit*>(builtins.blitlist.search(mode.name));
      if(!blit || blit->type!=Blit::LINEAR || !blit->fun)continue;
      result[m]=blit->fun;
    }return result;
  }();
  const auto &profile=profiles[&mode-linear_modes];
  return callback && callback==profile;
#endif
}
// Some SDL builds truncate the vertical interpolation before the horizontal
// pass. Only admit the single-truncation profile used by placement.frag.
bool linear_profile() {
  std::uint32_t input[4]={0,0x01010101,0x01010101,0x02020202};
  freej_mixer::Surface scratch(nullptr,SDL_DestroySurface);
  freej_mixer::Placed result{};
  if(!freej_mixer::place({input,2,2,8},{0,0,1,1},LayoutFit::stretch,scratch,result))return false;
  return static_cast<const std::uint32_t*>(result.frame.pixels)[0]==0x01010101;
}
int qualify_blend(bool source_only=false) {
  bool scalar=true,simd=true;
  for(bool sourceAlpha:{false,true})for(int width:{3,5,8,9})for(unsigned alpha:{0,1,127,128,254,255}) {
    if(source_only && !sourceAlpha)continue;
    std::vector<std::uint32_t> input(width*3),output(width*3);
    for(unsigned i=0;i<input.size();++i) {
      input[i]=((i*71+alpha)%256<<24)|0x00f70040u;
      output[i]=0x8000fcafu;
    }
    freej_mixer::Surface source(SDL_CreateSurfaceFrom(width,3,freej_mixer::pixel_format(sourceAlpha),input.data(),width*4),SDL_DestroySurface);
    freej_mixer::Surface target(SDL_CreateSurfaceFrom(width,3,freej_mixer::pixel_format(),output.data(),width*4),SDL_DestroySurface);
    if(!source || !target || !SDL_SetSurfaceBlendMode(source.get(),SDL_BLENDMODE_BLEND) ||
       !SDL_SetSurfaceAlphaMod(source.get(),sourceAlpha?255:alpha) ||
       !SDL_BlitSurface(source.get(),nullptr,target.get(),nullptr))return -1;
    for(unsigned i=0;i<output.size();++i) {
      const unsigned factor=sourceAlpha?input[i]>>24:alpha;
      std::uint32_t normal=0,vector=0;
      for(unsigned channel=0;channel<4;++channel) {
        const unsigned before=(0x8000fcafu>>(8*channel))&255;
        const unsigned src=channel==3?255:(input[i]>>(8*channel))&255;
        const unsigned combined=(src*factor+before*(255-factor))/255;
        const unsigned full=channel==3 && !sourceAlpha?255:combined;
        const unsigned s=!sourceAlpha && alpha==128 && channel!=3?(src+before)/2:full;
        const bool tail=!sourceAlpha && alpha!=255 && i%width>=unsigned(width-width%4);
        const unsigned v=tail && channel!=0?before:full;
        normal|=s<<(8*channel);vector|=v<<(8*channel);
      }
      scalar=scalar && output[i]==normal;simd=simd && output[i]==vector;
    }
  }
  return simd?1:scalar?0:-1;
}
}
int blend_profile() { static const int profile=qualify_blend();return profile; }
bool Placement::supported() const { return std::strcmp(reason,"none")==0; }
Placement plan_placement(const FrozenDraw &draw,int width,int height,bool live_show) {
  Placement p;
  const auto reject=[&](const char *why) { p.reason=why;return p; };
  if (!draw.cpu_reason.empty()) return reject("snapshot-unavailable");
  if (width<=0 || height<=0 || width>8192 || height>8192) return reject("output-extent");
  int sw=draw.geometry.w,sh=draw.geometry.h;
  if (!sw || !sh) return p;
  if (sw>8192 || sh>8192) return reject("source-extent");
  if (draw.raster_placement) {
    const auto &raster = *draw.raster_placement;
    if (!raster.valid()) return reject("svg-raster-placement");
    const auto box = raster.visible(width, height);
    if (box.left >= box.right || box.top >= box.bottom) return p;
    p.destination = {raster.x, raster.y, raster.width, raster.height};
    p.scissor = {box.left, box.top, box.right - box.left, box.bottom - box.top};
    p.sampling = {raster.x, raster.y, 3, raster.flags(), raster.width, raster.height, 0, 0,
                  0, 0, sw, sh, 9, 0, raster.opacity, 0, 0, 0, 0, 0};
    return p;
  }
  int operation=0,alpha=255;
  if(draw.blit_type==Blit::LINEAR) {
    const auto *mode=linear_mode(draw.blit_name);
    if(!mode)return reject("unsupported-operation");
    if(!qualified_linear(*mode,draw.cpu_fun))return reject("unqualified-linear-callback");
    operation=mode->operation;
    if(mode->parameter) {
      if(draw.parameters.size()!=1 || draw.parameters[0].type!=Parameter::NUMBER || draw.parameters[0].value.size()<sizeof(float))
        return reject("linear-parameter");
      float live;std::memcpy(&live,draw.parameters[0].value.data(),sizeof(live));
      if(!std::isfinite(live) || live<0 || live>=256)return reject("linear-conversion");
      alpha=static_cast<unsigned char>(live);
    } else if(!draw.parameters.empty())return reject("linear-parameter");
  } else if(draw.blit_type!=Blit::SDL)return reject("unsupported-operation");
  else if(draw.blit_name=="ALPHA") {
    operation=1;
    if(draw.parameters.empty() || draw.parameters[0].type!=Parameter::NUMBER || draw.parameters[0].value.size()<sizeof(float))
      return reject("alpha-parameter");
    float live;std::memcpy(&live,draw.parameters[0].value.data(),sizeof(live));
    if(!std::isfinite(live) || live<0 || live>=256)return reject("alpha-conversion");
    alpha=static_cast<unsigned char>(live);
  } else if(draw.blit_name=="SRCALPHA")operation=2;
  else if(draw.blit_name!="SDL")return reject("unsupported-operation");
  // SDL can select different implementations for surface and pixel alpha.
  int profile=blend_profile();
  if(live_show && operation==2 && profile<0) {
    static const int source_profile=qualify_blend(true);
    profile=source_profile;
  }
  if(operation>0 && operation<3 && profile<0)return reject("unqualified-blend");
  const int opacity=draw.placement.enabled?draw.placement.opacity:255;
  // hidden records the previous CPU crop, not visibility at this show tick.
  // Recompute coverage from the current transform and layout below.
  const bool transformed=draw.rotating || draw.zooming;
  const double angle=draw.rotating ? draw.angle : 0;
  const double zx=transformed ? draw.zoom_x : 1;
  const double zy=draw.rotating ? zx : draw.zooming ? draw.zoom_y : 1;
  if (!std::isfinite(angle) || !std::isfinite(zx) || !std::isfinite(zy)) return reject("nonfinite-transform");
  if (transformed && draw.antialias) return reject("filtered-transform");
  // Bound conversions and all signed fixed-point intermediates before drawing.
  if (transformed && (std::abs(zx)<0.25 || std::abs(zy)<0.25 ||
                      std::abs(zx)>16 || std::abs(zy)>16 || std::abs(angle)>360000))
    return reject("transform-range");
  int dw=sw,dh=sh;
  int a=65536,b=0,c=0,d=65536,bx=0,by=0,mode=0,flip=0;
  if (transformed) {
    flip=(zx<0?1:0)|(zy<0?2:0);
    if (draw.rotating && std::abs(angle)>0.001) {
      const double radians=angle*(std::acos(-1.0)/180.0);
      const double cosine=std::cos(radians)*std::abs(zx),sine=std::sin(radians)*std::abs(zx);
      const double hw=std::ceil(std::abs(cosine*(sw/2))+std::abs(sine*(sh/2)));
      const double hh=std::ceil(std::abs(sine*(sw/2))+std::abs(cosine*(sh/2)));
      if (hw>4096 || hh>4096) return reject("transform-extent");
      dw=2*std::max(1,int(hw));dh=2*std::max(1,int(hh));
      const double inverse=65536.0/(zx*zx);
      a=int(cosine*inverse);c=int(sine*inverse);b=-c;d=a;
      const auto xbase=std::int64_t(dw/2)*65536-std::int64_t(a)*(dw/2)+std::int64_t(c)*(dh/2)+std::int64_t(sw-dw)*32768;
      const auto ybase=std::int64_t(dh/2)*65536-std::int64_t(c)*(dw/2)-std::int64_t(a)*(dh/2)+std::int64_t(sh-dh)*32768;
      if (std::abs(xbase)+std::int64_t(std::abs(a))*dw+std::int64_t(std::abs(b))*dh>INT32_MAX ||
          std::abs(ybase)+std::int64_t(std::abs(c))*dw+std::int64_t(std::abs(d))*dh>INT32_MAX)
        return reject("fixed-point-range");
      bx=int(xbase);by=int(ybase);mode=2;
    } else {
      const double w=sw*std::abs(zx),h=sh*std::abs(zy);
      if (w>8192 || h>8192) return reject("transform-extent");
      dw=std::max(1,int(w));dh=std::max(1,int(h));
      a=int(65536.0*float(sw)/float(dw));d=int(65536.0*float(sh)/float(dh));mode=1;
    }
  }
  std::int64_t x=draw.geometry.x-(dw-sw)/2,y=draw.geometry.y-(dh-sh)/2;
  if (draw.placement.enabled) {
    const auto &box=draw.placement;
    if (box.width<0 || box.height<0) return reject("layout-extent");
    if (!box.width || !box.height) return p;
    if (box.width>8192 || box.height>8192 || box.fit<0 || box.fit>2) return reject("layout-range");
    // fit_layout_rects performs integer centering; bound its coordinate additions.
    if (std::abs(std::int64_t(box.x))>INT32_MAX-8192 || std::abs(std::int64_t(box.y))>INT32_MAX-8192)
      return reject("layout-range");
    SDL_Rect crop{0,0,dw,dh},dest{box.x,box.y,box.width,box.height};
    fit_layout_rects(crop,dest,static_cast<LayoutFit>(box.fit));
    // CPU place() bypasses resampling on this exact condition, including cover.
    if (dest.w!=dw || dest.h!=dh) {
      if (!live_show || transformed || (operation!=0 && operation!=2)) return reject("filtered-layout");
      static const bool qualified=linear_profile();
      if(!qualified)return reject("unqualified-linear-sampling");
      dw=dest.w;dh=dest.h;
      mode=4;
      a=crop.w*65536/dw;d=crop.h*65536/dh;
      bx=crop.x;by=crop.y;sw=crop.w;sh=crop.h;
    }
    x=dest.x;y=dest.y;
  }
  p.destination={int(x),int(y),dw,dh};
  const auto left=std::max<std::int64_t>(0,x),top=std::max<std::int64_t>(0,y);
  const auto right=std::min<std::int64_t>(width,x+dw),bottom=std::min<std::int64_t>(height,y+dh);
  if (right>left && bottom>top) p.scissor={int(left),int(top),int(right-left),int(bottom-top)};
  p.sampling={int(x),int(y),mode,flip,a,b,c,d,bx,by,sw,sh,operation,alpha,opacity,profile,p.scissor.x,p.scissor.w,0,0};
  return p;
}
namespace {
void checked(bool value) { if (!value) throw std::runtime_error(SDL_GetError()); }
}
PlacementRenderer::PlacementRenderer(SDL_GPUDevice *device):device_(device) {
  try {
    const auto assets=freej::gpu::shader_assets();
    vertex_=SDL_CreateGPUShader(device_,&assets[4].info);checked(vertex_);
    fragment_=SDL_CreateGPUShader(device_,&assets[3].info);checked(fragment_);
    pipeline_=freej::gpu::create_placement_pipeline(device_,vertex_,fragment_);checked(pipeline_);
    SDL_GPUSamplerCreateInfo sample{};
    sample.address_mode_u=sample.address_mode_v=sample.address_mode_w=SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler_=SDL_CreateGPUSampler(device_,&sample);checked(sampler_);
  } catch (...) { release();throw; }
}
void PlacementRenderer::release() {
  if (sampler_) SDL_ReleaseGPUSampler(device_,sampler_);
  if (pipeline_) SDL_ReleaseGPUGraphicsPipeline(device_,pipeline_);
  if (fragment_) SDL_ReleaseGPUShader(device_,fragment_);
  if (vertex_) SDL_ReleaseGPUShader(device_,vertex_);
}
PlacementRenderer::~PlacementRenderer() { release(); }
void PlacementRenderer::encode(SDL_GPUCommandBuffer *command,SDL_GPUTexture *target,int width,int height,
                              const std::vector<Placement> &plans,const std::vector<SDL_GPUTexture*> &sources) {
  if (plans.size()!=sources.size() || width<=0 || height<=0) throw std::runtime_error("placement bindings");
  for (const auto &plan:plans) if (!plan.supported()) throw std::runtime_error(plan.reason);
  for (const auto &plan:plans) if(!plan.empty() && (plan.sampling[12] || plan.sampling[14]!=255))
    throw std::runtime_error("composite target required");
  SDL_GPUColorTargetInfo color{};color.texture=target;color.load_op=SDL_GPU_LOADOP_CLEAR;color.store_op=SDL_GPU_STOREOP_STORE;
  auto *render=SDL_BeginGPURenderPass(command,&color,1,nullptr);checked(render);
  SDL_BindGPUGraphicsPipeline(render,pipeline_);
  for (std::size_t i=0;i<plans.size();++i) {
    const auto &p=plans[i];if (p.empty()) continue;
    const float transform[]={2.f*p.destination.w/width,-2.f*p.destination.h/height,
      2.f*p.destination.x/width-1.f,1.f-2.f*p.destination.y/height};
    SDL_PushGPUVertexUniformData(command,0,transform,sizeof(transform));
    SDL_PushGPUFragmentUniformData(command,0,p.sampling.data(),sizeof(p.sampling));
    SDL_SetGPUScissor(render,&p.scissor);
    const SDL_GPUTextureSamplerBinding texture[]={{sources[i],sampler_},{sources[i],sampler_}};
    SDL_BindGPUFragmentSamplers(render,0,texture,2);SDL_DrawGPUPrimitives(render,6,1,0,0);
  }
  SDL_EndGPURenderPass(render);
}
std::uint64_t PlacementRenderer::composite(SDL_GPUCommandBuffer *command,SDL_GPUTexture *target,SDL_GPUTexture *scratch,int width,int height,
                                 const std::vector<Placement> &plans,const std::vector<SDL_GPUTexture*> &sources,
                                 const std::array<float,4> &clear,SDL_GPUTexture *initial) {
  if((scratch && scratch==target) || plans.size()!=sources.size() || width<=0 || height<=0)
    throw std::runtime_error("composite bindings");
  for(std::size_t i=0;i<plans.size();++i)
    if(!plans[i].supported() || sources[i]==target || (scratch && sources[i]==scratch) ||
       (plans[i].reads_destination() && !scratch))throw std::runtime_error("composite preflight");
  if(initial && (initial==target || initial==scratch))throw std::runtime_error("history feedback");
  std::uint64_t copies=0;
  const auto copy_texture=[&](auto *from,auto *to) {
    auto *copy=SDL_BeginGPUCopyPass(command);checked(copy);
    const SDL_GPUTextureLocation a{from,0,0,0,0,0},b{to,0,0,0,0,0};
    SDL_CopyGPUTextureToTexture(copy,&a,&b,width,height,1,false);SDL_EndGPUCopyPass(copy);
    ++copies;
  };
  SDL_GPUColorTargetInfo color{};color.texture=target;color.load_op=SDL_GPU_LOADOP_CLEAR;color.store_op=SDL_GPU_STOREOP_STORE;
  color.clear_color={clear[0],clear[1],clear[2],clear[3]};
  SDL_GPURenderPass *render=nullptr;
  if(initial)copy_texture(initial,target);
  else {render=SDL_BeginGPURenderPass(command,&color,1,nullptr);checked(render);SDL_EndGPURenderPass(render);}
  auto *previous=target;
  for(std::size_t i=0;i<plans.size();++i) {
    const auto &p=plans[i];if(p.empty())continue;
    const bool reads=p.reads_destination();
    auto *next=reads?(previous==target?scratch:target):previous;
    const auto &bounds=p.destination;
    const auto &clip=p.scissor;
    const bool overwrite=reads && clip.x==0 && clip.y==0 && clip.w==width && clip.h==height &&
        bounds.x<=0 && bounds.y<=0 &&
        std::int64_t(bounds.x)+bounds.w>=width && std::int64_t(bounds.y)+bounds.h>=height;
    if(reads && !overwrite)copy_texture(previous,next);
    color.texture=next;
    color.load_op=overwrite?SDL_GPU_LOADOP_DONT_CARE:SDL_GPU_LOADOP_LOAD;
    render=SDL_BeginGPURenderPass(command,&color,1,nullptr);checked(render);
    SDL_BindGPUGraphicsPipeline(render,pipeline_);
    const float transform[]={2.f*bounds.w/width,-2.f*bounds.h/height,
      2.f*bounds.x/width-1.f,1.f-2.f*bounds.y/height};
    // The placement fragment shader uses absolute pixel coordinates and
    // writes RGBA on every path. With full bounds and scissor, draw an exact
    // viewport quad while sampling the separate previous texture.
    constexpr float full_viewport[]={2.f,-2.f,-1.f,1.f};
    SDL_PushGPUVertexUniformData(command,0,overwrite?full_viewport:transform,sizeof(transform));
    SDL_PushGPUFragmentUniformData(command,0,p.sampling.data(),sizeof(p.sampling));
    SDL_SetGPUScissor(render,&p.scissor);
    const SDL_GPUTextureSamplerBinding textures[]={{sources[i],sampler_},{reads?previous:sources[i],sampler_}};
    SDL_BindGPUFragmentSamplers(render,0,textures,2);SDL_DrawGPUPrimitives(render,6,1,0,0);
    SDL_EndGPURenderPass(render);previous=next;
  }
  if(previous!=target)copy_texture(previous,target);
  return copies;
}
}
