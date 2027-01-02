// SPDX-License-Identifier: GPL-3.0-or-later
#include "presenter.h"
#include "../engine/frame_diagnostics.h"
#ifdef FREEJ_GPU_REVIEW
#include "../gpu/editor_export.h"
#include "../gpu/editor_review.h"
#endif
#include "../engine/frame_diagnostics.h"
#include "../media/nv12.h"
#include <layout_fit.h>
#include <cstdlib>
#include <iostream>
#include <stdexcept>

namespace freej_windows {
std::string display_driver;
namespace {
void require(bool ok) {
  if (!ok) throw std::runtime_error(std::string("SDL presentation: ") + SDL_GetError());
}

// Verify the same streaming texture path used for real frames. Creating
// a device alone doesn't establish that it can draw into this window.
bool check_draw(SDL_Renderer *r) {
  std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)> texture{
    SDL_CreateTexture(r,SDL_PIXELFORMAT_RGBA32,SDL_TEXTUREACCESS_STREAMING,1,1), SDL_DestroyTexture};
  const Uint8 color[]={17,93,187,255};
  const SDL_FRect target{0,0,1,1};
  if (!texture || !SDL_RenderClear(r) || !SDL_UpdateTexture(texture.get(),nullptr,color,4) ||
      !SDL_RenderTexture(r,texture.get(),nullptr,&target)) return false;
  SDL_Rect pixel{0,0,1,1};
  std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)> read{
    SDL_RenderReadPixels(r,&pixel),SDL_DestroySurface};
  Uint8 red,green,blue,alpha;
  return read && SDL_ReadSurfacePixel(read.get(),0,0,&red,&green,&blue,&alpha) &&
         red==color[0] && green==color[1] && blue==color[2] && SDL_RenderClear(r) && SDL_RenderPresent(r);
}
}

SDL_Renderer *create_display(SDL_Window *window,const std::string &mode) {
  if (mode=="off") return nullptr;
  for (const char *name : {"vulkan","direct3d12","direct3d11"}) {
    if (mode!="auto" && mode!=name) continue;
    SDL_Renderer *r=SDL_CreateRenderer(window,name);
    if (!r) continue;
    if (check_draw(r)) return r;
    SDL_DestroyRenderer(r);
  }
  if (mode!="auto") throw std::runtime_error(mode+" display unavailable: "+SDL_GetError());
  return nullptr;
}

int probe_display(const std::string &mode) {
  std::string driver="none", reason="off";
  if (mode!="off") {
    reason="unavailable";
    if (SDL_InitSubSystem(SDL_INIT_VIDEO)) {
      auto *window=SDL_CreateWindow("FreeJ GPU probe",64,64,SDL_WINDOW_HIDDEN);
      if (window) {
        try {
          if (auto *r=create_display(window,mode)) {
            driver=SDL_GetRendererName(r);
            reason="verified";
            SDL_DestroyRenderer(r);
          }
        } catch (const std::exception &error) { std::cerr << error.what() << '\n'; }
        SDL_DestroyWindow(window);
      }
      SDL_QuitSubSystem(SDL_INIT_VIDEO);
    }
  }
  const bool gpu=driver!="none";
  std::cout << "GPU presentation=vulkan,direct3d12,direct3d11 requested=" << mode
            << " driver=" << driver << " draw=" << (gpu?"verified":"unverified")
            << " used=" << (gpu?"gpu":"cpu") << " reason=" << reason
#ifdef FREEJ_GPU_REVIEW
            << " timeline_compositor=vulkan"
#else
            << " timeline_compositor=cpu"
#endif
            << " profile=windows-lite\n";
  return !gpu && mode!="auto" && mode!="off" ? 2 : 0;
}

std::string selected_display() {
  if (!display_driver.empty()) return display_driver;
  const char *env=std::getenv("FREEJ_GPU");
  const std::string mode=env && *env ? env : "auto";
  if (mode!="auto" && mode!="off" && mode!="vulkan" && mode!="direct3d12" && mode!="direct3d11")
    throw std::invalid_argument("FREEJ_GPU requires auto, off, vulkan, direct3d12 or direct3d11");
  return mode;
}

freej_edit::EditorGpuOptions editor_gpu_options(const std::string &display,bool report_display) {
  using namespace freej_edit;
  EditorGpuOptions options;
  options.file.mode=parse_editor_gpu(display).value_or(GpuMode::presentation_only);
  options.review.presentation=[display](SDL_Window *window) {
    if (auto *renderer=create_display(window,display)) return renderer;
    return SDL_CreateRenderer(window,"software");
  };
  options.review.report_display=report_display;
#ifdef FREEJ_GPU_REVIEW
  options.file.factory=freej_gpu::create_editor_export;
  if (options.file.mode==GpuMode::vulkan) {
    options.review.mode=GpuMode::vulkan;
    options.review.factory=freej_gpu::create_editor_review;
  }
#endif
  return options;
}

void Presenter::open(SDL_Window *window) {
  renderer.reset(create_display(window,selected_display()));
  if (!display_driver.empty())
    std::cerr << "FreeJ display=" << (renderer ? SDL_GetRendererName(renderer.get()) : "cpu") << '\n';
}

bool Presenter::supports_nv12() const {
  if (!renderer) return false;
  const char *driver=SDL_GetRendererName(renderer.get());
  // SDL's Vulkan YCbCr sampler consumes the specified chroma location.
  // Other renderers may expose NV12 but use a fixed chroma sampling rule.
  if (!driver || std::string_view(driver)!="vulkan") return false;
  auto *formats=static_cast<const SDL_PixelFormat *>(SDL_GetPointerProperty(
      SDL_GetRendererProperties(renderer.get()),SDL_PROP_RENDERER_TEXTURE_FORMATS_POINTER,nullptr));
  if (formats)
    for (;*formats!=SDL_PIXELFORMAT_UNKNOWN;++formats)
      if (*formats==SDL_PIXELFORMAT_NV12) return true;
  return false;
}

bool Presenter::present_nv12(const std::shared_ptr<const freej_media::Nv12> &planes) {
  // Keep cropped or odd textures on the plane-aware CPU view where sampling
  // can retain the original coded coordinates across renderer backends.
  if (!planes || !planes->valid() || !supports_nv12() ||
      planes->left || planes->top || planes->right || planes->bottom ||
      (planes->width&1) || (planes->height&1)) return false;
  const auto base=planes->bt709 ?
      (planes->full ? SDL_COLORSPACE_BT709_FULL : SDL_COLORSPACE_BT709_LIMITED) :
      (planes->full ? SDL_COLORSPACE_BT601_FULL : SDL_COLORSPACE_BT601_LIMITED);
  const auto chroma=planes->chroma==freej_media::Nv12::Chroma::center ? SDL_CHROMA_LOCATION_CENTER : SDL_CHROMA_LOCATION_LEFT;
  const auto color=static_cast<SDL_Colorspace>(SDL_DEFINE_COLORSPACE(SDL_COLORSPACETYPE(base),SDL_COLORSPACERANGE(base),
      SDL_COLORSPACEPRIMARIES(base),SDL_COLORSPACETRANSFER(base),SDL_COLORSPACEMATRIX(base),chroma));
  const int w=int(planes->width),h=int(planes->height);
  auto *r=renderer.get();
  if (!plane_texture || plane_texture->w!=w || plane_texture->h!=h || plane_color!=color) {
    const auto properties=SDL_CreateProperties();
    if (!properties) return false;
    const bool configured=SDL_SetNumberProperty(properties,SDL_PROP_TEXTURE_CREATE_COLORSPACE_NUMBER,color) &&
      SDL_SetNumberProperty(properties,SDL_PROP_TEXTURE_CREATE_FORMAT_NUMBER,SDL_PIXELFORMAT_NV12) &&
      SDL_SetNumberProperty(properties,SDL_PROP_TEXTURE_CREATE_ACCESS_NUMBER,SDL_TEXTUREACCESS_STREAMING) &&
      SDL_SetNumberProperty(properties,SDL_PROP_TEXTURE_CREATE_WIDTH_NUMBER,w) &&
      SDL_SetNumberProperty(properties,SDL_PROP_TEXTURE_CREATE_HEIGHT_NUMBER,h);
    plane_texture.reset(configured ? SDL_CreateTextureWithProperties(r,properties) : nullptr);
    SDL_DestroyProperties(properties);
    uploaded_planes.reset();
    if (!plane_texture ||
        SDL_GetNumberProperty(SDL_GetTextureProperties(plane_texture.get()),SDL_PROP_TEXTURE_COLORSPACE_NUMBER,0)!=color ||
        !SDL_SetTextureBlendMode(plane_texture.get(),SDL_BLENDMODE_NONE) ||
        !SDL_SetTextureScaleMode(plane_texture.get(),SDL_SCALEMODE_NEAREST)) {
      plane_texture.reset();
      return false;
    }
    plane_color=color;
  }
  int width,height;
  if (!SDL_GetRenderOutputSize(r,&width,&height)) return false;
  if (width<=0 || height<=0) return true;
  namespace observation=freej_engine::observation;
  observation::Phase presenting(observation::Stage::present);
  if (uploaded_planes.lock()!=planes) {
    observation::Phase upload(observation::Stage::transfer);
    if (!SDL_UpdateNVTexture(plane_texture.get(),nullptr,planes->y.data(),w,planes->uv.data(),int(planes->pitch())))
      return false;
    upload.payload(planes->y.size()+planes->uv.size());
    uploaded_planes=planes;
  }
  SDL_Rect box{0,0,width,height};contain_layout_rect(box,w,h);
  const SDL_FRect dst{float(box.x),float(box.y),float(box.w),float(box.h)};
  const bool presented=SDL_SetRenderDrawColor(r,0,0,0,255) && SDL_RenderClear(r) &&
      SDL_RenderTexture(r,plane_texture.get(),nullptr,&dst) && SDL_RenderPresent(r);
  if (presented) presenting.count(observation::Counter::calls,1);
  return presented;
}

freej_show::Presentation Presenter::present(SDL_Window &window, SDL_Surface &canvas,
                                              std::optional<std::uint64_t> source_frame) {
  freej_engine::observation::live([&](auto &work) {
    // SDL owns the renderer name. Only keep literals past renderer teardown.
    const std::string_view name=renderer?SDL_GetRendererName(renderer.get()):"cpu";
    work.presenter=name=="vulkan"?"vulkan":name=="direct3d12"?"direct3d12":
      name=="direct3d11"?"direct3d11":name=="cpu"?"cpu":"sdl";
  });
  if (!renderer) return freej_show::present_canvas(window,canvas,source_frame);
  auto *r=renderer.get();
  int width,height;
  require(SDL_GetRenderOutputSize(r,&width,&height));
  SDL_Rect box{0,0,width,height};
  if (width<=0 || height<=0) return {width,height,box};
  contain_layout_rect(box,canvas.w,canvas.h);
  if (!texture || texture->w!=canvas.w || texture->h!=canvas.h || format!=canvas.format) {
    format=canvas.format;
    texture.reset(SDL_CreateTexture(r,format,SDL_TEXTUREACCESS_STREAMING,canvas.w,canvas.h));
    require(texture && SDL_SetTextureBlendMode(texture.get(),SDL_BLENDMODE_NONE) &&
            SDL_SetTextureScaleMode(texture.get(),SDL_SCALEMODE_NEAREST));
  }
  SDL_FRect dst{float(box.x),float(box.y),float(box.w),float(box.h)};
  namespace observation=freej_engine::observation;
  observation::Phase presenting(observation::Stage::present,{source_frame,{}});
  {
    observation::Phase upload(observation::Stage::transfer,{source_frame,{}});
    require(SDL_UpdateTexture(texture.get(),nullptr,canvas.pixels,canvas.pitch));
    upload.payload(std::uint64_t(canvas.w)*canvas.h*SDL_BYTESPERPIXEL(canvas.format));
  }
  require(SDL_SetRenderDrawColor(r,0,0,0,255) && SDL_RenderClear(r) &&
          SDL_RenderTexture(r,texture.get(),nullptr,&dst) && SDL_RenderPresent(r));
  presenting.count(observation::Counter::calls,1);
  return {width,height,box};
}
}
