// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "history.h"
#include "../show_observation.h"
#include <mixer.h>

namespace freej_gpu {
// A standalone show owns one borrowed window claim. Construct, render and
// destroy on the native thread, with the window outliving this object.
class LiveShow final {
public:
  using Clock=std::chrono::steady_clock;
  using Sample=std::function<std::vector<freej_mixer::Draw>()>;
  enum class Display { cpu, deferred, presented };
  explicit LiveShow(SDL_Window&, std::uint64_t budget=0, bool deadline=false);
  ~LiveShow();
  // A CPU result has no GPU window claim. A deferred result owns a composed
  // generation which the native event loop may present without sampling.
  Display render(SDL_Surface&, const Sample&, bool clear, bool cpu_required,
                 std::chrono::nanoseconds timestamp);
  std::optional<Display> retry(Clock::time_point now);
  freej_show::ObservedPixels observe(SDL_Surface&,std::uint64_t index,std::chrono::nanoseconds,
                                    freej_show::PixelObserver);
  void resize();
#ifdef FREEJ_GPU_TESTING
  void test_pool(const std::function<void(ResourcePool&,FrameToken)>&);
  const HistoryCosts &test_costs() const { return canvas_.costs(); }
#endif
private:
  enum class Attempt { presented, deferred, refused, failed };
  Attempt present(const CanvasInput&);
  Attempt present_committed(Clock::time_point);
  void retire();
  void render_cpu(SDL_Surface&, std::span<const freej_mixer::Draw>, bool clear);
  void render_frozen(SDL_Surface&, const CanvasInput&);

  const char *present_mode_="vsync";
  SDL_Window &window_;
  DeviceOwner owner_;
  HistoryCanvas canvas_;
  freej_mixer::Renderer mixer_;
  std::optional<CanvasInput> latest_;
  std::optional<Clock::time_point> retry_at_;
};
}
