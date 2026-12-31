// SPDX-License-Identifier: GPL-3.0-or-later
#include "show_host.h"
#include "../editor/show.h"
#include <condition_variable>
#include <limits>
#include <mutex>
#include <thread>

namespace freej_edit {

// A SpiderMonkey context must stay on its creating thread. A clip keeps
// one worker and at most one requested picture, even on a long forward seek.
struct TimelineShow::State final : Host {
  std::mutex mutex;
  std::condition_variable changed;
  freej_windows::ShowHost *running = nullptr;
  bool done = false;
  freej_engine::ShowFrameSlot frames;
  std::exception_ptr failure;
  std::thread worker;

  State(const std::filesystem::path &path, int width, int height, freej_show::Ratio cadence, std::int64_t count) {
    constexpr auto limit = std::numeric_limits<int>::max();
    if (count > limit || cadence.num > limit || cadence.den > limit)
      throw Error("invalid_request", "/show", "show exceeds the supported frame count or cadence");
    freej_show::ShowExport output;
    output.width = width;
    output.height = height;
    output.fps_num = int(cadence.num);
    output.fps_den = int(cadence.den);
    output.frames = int(count);
    const auto bytes = path.u8string();
    worker = std::thread([this, file = std::string(bytes.begin(),bytes.end()), output] {
      try {
        freej_windows::ShowHost host;
        {
          std::unique_lock lock(mutex);
          changed.wait(lock,[&] { return frames.stopped() || frames.requested(0); });
          if (frames.stopped()) return;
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
    changed.wait(lock, [&] { return frames.stopped() || frames.requested(index); });
    if (frames.stopped()) return false;
    if (frames.passed(index)) return true;
    auto frame = std::make_shared<freej_engine::Frame>();
    frame->layout = {unsigned(surface.w), unsigned(surface.h), std::size_t(surface.w) * 4,
                     freej_engine::FrameFormat::bgra32};
    frame->pixels.resize(std::size_t(surface.w) * surface.h);
    if (!SDL_ConvertPixels(surface.w, surface.h, surface.format, surface.pixels, surface.pitch,
                           SDL_PIXELFORMAT_ARGB8888, frame->pixels.data(), surface.w * 4))
      throw std::runtime_error(SDL_GetError());
    frames.publish(index,std::move(frame));
    changed.notify_all();
    changed.wait(lock, [&] { return frames.stopped() || frames.passed(index); });
    return !frames.stopped();
  }

  ~State() override {
    {
      std::lock_guard lock(mutex);
      frames.stop();
      if (running) running->quit();
      changed.notify_all();
    }
    worker.join();
  }

  freej_engine::FrameLease advance(std::int64_t index,const std::function<void()> &checkpoint,
      std::stop_token stop) override {
    std::unique_lock lock(mutex);
    frames.request(index);
    changed.notify_all();
    while (!frames.snapshot(index) && !done) {
      lock.unlock();
      if (checkpoint) checkpoint();
      if (stop.stop_requested())
        throw freej_engine::CompositionFailure(freej_engine::CompositionError::cancelled,"composition cancelled");
      lock.lock();
      changed.wait_for(lock, std::chrono::milliseconds(10),
                       [&] { return frames.snapshot(index) || done; });
    }
    if (failure) {
      try { std::rethrow_exception(failure); }
      catch (const std::exception &error) { throw Error("script_error", "/show", error.what()); }
    }
    return frames.snapshot(index);
  }
};

std::unique_ptr<TimelineShow::Host> TimelineShow::open(std::stop_token) {
  return std::make_unique<State>(path_,width_,height_,cadence_,count_);
}
}
