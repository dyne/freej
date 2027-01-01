// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../editor/gpu_options.h"
#include "../show_export.h"
#include <SDL3/SDL.h>
#include <string>

namespace freej_media { struct Nv12; }
namespace freej_windows {
// The CLI selects its driver before starting any playback threads.
extern std::string display_driver;
std::string selected_display();
int probe_display(const std::string &mode);
SDL_Renderer *create_display(SDL_Window *window, const std::string &mode);
freej_edit::EditorGpuOptions editor_gpu_options(const std::string &display,bool report_display);

class Presenter {
  std::unique_ptr<SDL_Renderer,decltype(&SDL_DestroyRenderer)> renderer{nullptr,SDL_DestroyRenderer};
  std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)> texture{nullptr,SDL_DestroyTexture};
  std::unique_ptr<SDL_Texture,decltype(&SDL_DestroyTexture)> plane_texture{nullptr,SDL_DestroyTexture};
  std::weak_ptr<const freej_media::Nv12> uploaded_planes;
  SDL_PixelFormat format=SDL_PIXELFORMAT_UNKNOWN;
  SDL_Colorspace plane_color=SDL_COLORSPACE_UNKNOWN;
public:
  void open(SDL_Window *window);
  bool supports_nv12() const;
  bool present_nv12(const std::shared_ptr<const freej_media::Nv12> &planes);
  freej_show::Presentation present(SDL_Window &window, SDL_Surface &canvas,
                                   std::optional<std::uint64_t> source_frame = {});
};
}
