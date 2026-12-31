// SPDX-License-Identifier: GPL-3.0-or-later
#include "presenter.h"
#ifdef FREEJ_GPU_REVIEW
#include "../gpu/editor_export.h"
#include "../gpu/editor_review.h"
#endif
#include "../engine/frame_diagnostics.h"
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

freej_show::Presentation Presenter::present(SDL_Window &window, SDL_Surface &canvas,
                                              std::optional<std::uint64_t> source_frame) {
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
