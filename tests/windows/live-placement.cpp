// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/show_live.h"
#include <cstring>
#include <iostream>
#include <stdexcept>

using namespace freej_mixer;
namespace obs = freej_engine::observation;

/// Compare every byte, including clipped edges, against the production CPU mixer.
int main() try {
  if (!SDL_Init(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
  struct Quit { ~Quit() { SDL_Quit(); } } quit;
  std::unique_ptr<SDL_Window, decltype(&SDL_DestroyWindow)> window{
    SDL_CreateWindow("FreeJ placement", 320, 200, 0), SDL_DestroyWindow};
  if (!window) throw std::runtime_error(SDL_GetError());
  freej_gpu::LiveShow show(*window);
  obs::Ledger ledger(1, 32);
  obs::active = &ledger;
  Renderer mixer;
  auto check = [&](int w, int h, int sw, int sh, SDL_Rect box, LayoutFit fit, Uint8 opacity, bool gpu,
                   unsigned change=0, freej_engine::LiveEffect effect={}, unsigned passes=0, freej_engine::LiveEffect second={}) {
    Surface cpu(SDL_CreateSurface(w,h,pixel_format()),SDL_DestroySurface);
    Surface canvas(SDL_CreateSurface(w,h,pixel_format()),SDL_DestroySurface);
    std::vector<std::uint32_t> pixels(sw*sh);
    for (unsigned i=0; i<pixels.size(); ++i) pixels[i]=i*0x91837741u;
    pixels.back()^=change;
    std::vector<Draw> draws{{{pixels.data(),sw,sh,sw*4},box,fit,opacity,Operation::source_alpha}};
    if (effect) draws.front().effects.push_back(effect);
    if (second) draws.front().effects.push_back(second);
    if (!cpu || !canvas || !SDL_ClearSurface(cpu.get(),0,0,0,1) || mixer.render(cpu.get(),draws))
      throw std::runtime_error("CPU reference");
    show.render(*canvas,[&]{return draws;},true,!gpu && !effect,{});
    const auto read=show.observe(*canvas,0,{},freej_show::PixelObserver::capture);
    ledger.returned();
    const auto work=ledger.samples().back().live;
    std::cout << sw << "x" << sh << " -> " << box.w << "x" << box.h << " "
              << work.compositor << " draws=" << work.draws << " uploaded=" << work.upload_bytes
              << " fallback=" << (work.fallback?work.fallback:"none") << std::endl;
    if (gpu != (std::string_view(work.compositor)=="vulkan") || (gpu && (work.draws!=1+passes || work.effect_draws!=passes)))
      throw std::runtime_error("unexpected route");
    if (!read.frame || (gpu && !read.download_bytes)) throw std::runtime_error("missing readback");
    if (std::memcmp(cpu->pixels,read.frame->pixels.data(),w*h*4)) throw std::runtime_error("pixel mismatch");
    return work;
  };
  check(31,23,7,5,{-2,3,14,18},LayoutFit::contain,193,true);
  auto hit=check(31,23,7,5,{3,-1,17,11},LayoutFit::stretch,255,true);
  if (!hit.hits || hit.upload_bytes) throw std::runtime_error("placement invalidated static upload");
  auto changed=check(31,23,7,5,{3,-1,17,11},LayoutFit::stretch,255,true,0xffffffff);
  if (changed.hits || changed.upload_bytes!=140) throw std::runtime_error("stale upload");
  check(31,23,7,5,{0,22,31,1},LayoutFit::stretch,127,true);
  check(31,23,7,5,{2,3,10,10},LayoutFit::cover,255,true);
  check(31,23,7,5,{2,3,7,5},LayoutFit::stretch,200,false);
  check(1920,1200,640,400,{0,0,1920,1200},LayoutFit::stretch,255,true);
  check(1920,1200,1920,1200,{0,27,1920,1136},LayoutFit::stretch,255,true);
  freej_engine::LiveEffect sobel{freej_ops::Operation::sobel};
#if FREEJ_NATIVE_GPU_EFFECTS
  freej_engine::LiveEffect glow{freej_ops::Operation::glow,{3,95,21,178,0x33eeb2}};
  check(31,23,7,5,{-2,3,14,18},LayoutFit::contain,193,true,0,sobel,1);
  check(31,23,7,5,{0,0,31,23},LayoutFit::stretch,255,true,0,glow,4);
  check(31,23,7,5,{0,0,31,23},LayoutFit::stretch,255,true,0,sobel,5,glow);
  glow.glow.radius=0;
  check(31,23,7,5,{0,0,31,23},LayoutFit::stretch,255,true,1,glow,2);
  check(1920,1200,640,400,{0,0,1920,1200},LayoutFit::stretch,200,true,0,glow,2);
#else
  auto disabled=check(31,23,7,5,{0,0,31,23},LayoutFit::stretch,255,false,0,sobel);
  if (!disabled.fallback || std::string_view(disabled.fallback)!="gpu-effects-disabled")
    throw std::runtime_error("missing disabled effect fallback");
#endif
  // An observer requires CPU composition even on a Vulkan-capable machine.
  sobel.route=freej_engine::LiveEffect::Route::gpu;
  Surface canvas(SDL_CreateSurface(1,1,pixel_format()),SDL_DestroySurface);
  std::uint32_t pixel=0;
  Draw required{{&pixel,1,1,4},{0,0,1,1}};
  required.effects.push_back(sobel);
  bool rejected=false;
  try {
    show.render(*canvas,[&]{return std::vector<Draw>{required};},true,true,{});
  } catch (const std::runtime_error &error) {
    rejected=std::string_view(error.what()).find("cpu-observer")!=std::string_view::npos;
  }
  if (!rejected) throw std::runtime_error("required GPU filter silently fell back");
  obs::active = nullptr;
  ledger.finish();
  return 0;
} catch(const std::exception &error) {
  obs::active = nullptr;
  std::cerr << error.what() << '\n';
  return 1;
}
