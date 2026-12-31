// SPDX-License-Identifier: GPL-3.0-or-later
#include "../editor/windows_io.h"
#include "show_host.h"
#include "../editor/show.h"
#include <condition_variable>
#include <limits>
#include <mutex>
#include <thread>

namespace freej_edit {

// A SpiderMonkey context must stay on its creating thread. A clip keeps
// one worker and at most one requested picture, even on a long forward seek.
struct TimelineShow::State {
  std::mutex mutex;
  std::condition_variable changed;
  freej_windows::ShowHost *running = nullptr;
  bool closing = false, done = false;
  std::int64_t requested = -1, published = -1;
  freej_engine::FrameLease picture;
  std::exception_ptr failure;
  std::thread worker;

  State(const std::filesystem::path &path, int width, int height, Rational cadence, Rational end) {
    const auto count = ceiling(end * cadence);
    constexpr auto limit = std::numeric_limits<int>::max();
    if (count > limit || cadence.num > limit || cadence.den > limit)
      throw Error("invalid_request", "/show", "show exceeds the supported frame count or cadence");
    freej_show::ShowExport output;
    output.width = width;
    output.height = height;
    output.fps_num = int(cadence.num);
    output.fps_den = int(cadence.den);
    output.frames = int(count);
    worker = std::thread([this, file = win::utf8(path), output] {
      try {
        freej_windows::ShowHost host;
        {
          std::lock_guard lock(mutex);
          if (closing) return;
          running = &host;
        }
        try {
          host.timeline(file, output, [this](SDL_Surface &surface, int index) {
            return publish(surface, index);
          });
        } catch (...) {
          std::lock_guard lock(mutex);
          failure = std::current_exception();
        }
        std::lock_guard lock(mutex);
        running = nullptr;
      } catch (...) {
        std::lock_guard lock(mutex);
        failure = std::current_exception();
      }
      std::lock_guard lock(mutex);
      done = true;
      changed.notify_all();
    });
  }

  bool publish(SDL_Surface &surface, int index) {
    std::unique_lock lock(mutex);
    changed.wait(lock, [&] { return closing || requested >= index; });
    if (closing) return false;
    if (requested > index) return true;
    auto frame = std::make_shared<freej_engine::Frame>();
    frame->layout = {unsigned(surface.w), unsigned(surface.h), std::size_t(surface.w) * 4,
                     freej_engine::FrameFormat::bgra32};
    frame->pixels.resize(std::size_t(surface.w) * surface.h);
    if (!SDL_ConvertPixels(surface.w, surface.h, surface.format, surface.pixels, surface.pitch,
                           SDL_PIXELFORMAT_ARGB8888, frame->pixels.data(), surface.w * 4))
      throw std::runtime_error(SDL_GetError());
    picture = std::move(frame);
    published = index;
    changed.notify_all();
    changed.wait(lock, [&] { return closing || requested > index; });
    return !closing;
  }

  ~State() {
    {
      std::lock_guard lock(mutex);
      closing = true;
      if (running) running->quit();
      changed.notify_all();
    }
    worker.join();
  }
};

TimelineShow::TimelineShow(const std::filesystem::path &path, int width, int height, Rational cadence, Rational end)
  : state_(std::make_unique<State>(path, width, height, cadence, end)) {}
TimelineShow::~TimelineShow() = default;

freej_engine::FrameLease TimelineShow::frame(std::int64_t index, const std::function<void()> &checkpoint) {
  auto &state = *state_;
  std::unique_lock lock(state.mutex);
  state.requested = index;
  state.changed.notify_all();
  while (state.published != index && !state.done) {
    lock.unlock();
    if (checkpoint) checkpoint();
    lock.lock();
    state.changed.wait_for(lock, std::chrono::milliseconds(10),
                           [&] { return state.published == index || state.done; });
  }
  if (state.failure) {
    try { std::rethrow_exception(state.failure); }
    catch (const std::exception &error) { throw Error("script_error", "/show", error.what()); }
  }
  if (state.published != index) throw Error("script_error", "/show", "show ended before the requested frame");
  return state.picture;
}
}
