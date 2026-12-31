// SPDX-License-Identifier: GPL-3.0-or-later
#include "freej.h"
#include "../editor/windows_io.h"
#include "../editor/play.h"
#include "../editor/render.h"
#include "show_host.h"
#include "presenter.h"
#include "../show_request.h"
#include <js/Initialization.h>
#include <atomic>
#include <cstdio>
#include <stdexcept>
#include <utility>
#include <vector>

namespace {
thread_local char message[2048];
std::atomic_flag busy = ATOMIC_FLAG_INIT;
enum class Runtime { cold, ready, closed };
Runtime runtime = Runtime::cold;

int failure(const char *reason) noexcept {
  std::snprintf(message, sizeof(message), "%s", reason);
  return FREEJ_ERROR;
}

template<class Work>
int guarded(Work work) noexcept {
  if (busy.test_and_set()) return failure("FreeJ is already running");
  struct Release { ~Release() { busy.clear(); } } release;
  try {
    const int status = work();
    message[0] = 0;
    return status;
  } catch (const std::exception &error) {
    return failure(error.what());
  } catch (...) {
    return failure("unknown FreeJ error");
  }
}

void initialize() {
  if (runtime == Runtime::closed) throw std::runtime_error("FreeJ has shut down");
  // SpiderMonkey cannot be reinitialized after JS_ShutDown. Each show gets
  // a fresh context and worker, but the library lives across calls.
  if (runtime == Runtime::cold) {
    runtime = Runtime::closed;
    if (!JS_Init()) throw std::runtime_error("cannot initialize SpiderMonkey");
    runtime = Runtime::ready;
  }
}

void run(const char *script, const freej_windows::ShowExport *output,
         freej_windows::ShowHost::FrameSink sink = {}) {
  if (!script || !*script) throw std::invalid_argument("expected a JavaScript show path");
  initialize();
  freej_windows::ShowHost host;
  host.execute(script, output, {}, std::move(sink));
}

std::filesystem::path project_path(const char *path) {
  if (runtime == Runtime::closed) throw std::runtime_error("FreeJ has shut down");
  if (!path || !*path) throw std::invalid_argument("expected a project path");
  return std::filesystem::u8path(path);
}

std::filesystem::path movie_path(const char *path) {
  if (!path || !*path) throw std::invalid_argument("expected a new .mkv path");
  auto movie = std::filesystem::u8path(path);
  if (movie.extension() != ".mkv" && movie.extension() != ".MKV")
    throw std::invalid_argument("expected a .mkv path");
  return movie;
}

freej_windows::ShowExport settings(int width, int height, int fps, int frames) {
  if (!freej_show::valid_canvas(width, height, 4096))
    throw std::invalid_argument("show dimensions must be in [1, 4096]");
  if (!freej_show::valid_cadence({fps, 1}) || frames < 1 || frames > 86400 * fps)
    throw std::invalid_argument("expected 1 to 240 fps and one frame to one day of video");
  freej_windows::ShowExport output;
  output.width = width;
  output.height = height;
  output.fps_num = fps;
  output.frames = frames;
  return output;
}
}

int freej_play(const char *script) {
  return guarded([&] {
    run(script, nullptr);
    return FREEJ_OK;
  });
}

int freej_render(const char *script, const char *mkv, int width, int height, int fps, int frames) {
  return freej_render_ex(script, mkv, width, height, fps, frames, 0);
}

int freej_render_ex(const char *script, const char *mkv, int width, int height,
                    int fps, int frames, unsigned flags) {
  return guarded([&] {
    if (flags & ~FREEJ_H264) throw std::invalid_argument("invalid show export flags");
    auto output = settings(width, height, fps, frames);
    output.h264 = flags & FREEJ_H264;
    output.destination = movie_path(mkv);
    run(script, &output);
    return FREEJ_OK;
  });
}

int freej_play_project(const char *path) {
  return freej_play_project_ex(path, 0);
}

int freej_play_project_ex(const char *path, unsigned flags) {
  return guarded([&] {
    if (flags & ~FREEJ_ALLOW_SCRIPTS) throw std::invalid_argument("invalid playback flags");
    if (flags & FREEJ_ALLOW_SCRIPTS) initialize();
    const auto gpu=freej_windows::editor_gpu_options(freej_windows::selected_display(),false);
    freej_edit::play_project(project_path(path),flags & FREEJ_ALLOW_SCRIPTS,gpu.review);
    return FREEJ_OK;
  });
}

int freej_render_project(const char *path, const char *mkv) {
  return freej_render_project_ex(path, mkv, 0);
}

int freej_render_project_ex(const char *path, const char *mkv, unsigned flags) {
  return guarded([&] {
    if (flags & ~(FREEJ_ALLOW_SCRIPTS | FREEJ_H264)) throw std::invalid_argument("invalid project export flags");
    const bool scripts = flags & FREEJ_ALLOW_SCRIPTS;
    const auto input = project_path(path);
    const auto output = std::filesystem::absolute(movie_path(mkv));
    if (std::filesystem::exists(output)) throw std::runtime_error("output already exists");
    auto project = freej_edit::load_project(input);
    if (scripts) initialize();
    project.allow_scripts = scripts;
    project.select_layout(std::nullopt);
    const auto gpu=freej_windows::editor_gpu_options(freej_windows::selected_display(),false);
    // CLI renders may replace an existing movie. Publish under the SDK's
    // no-overwrite contract even if another writer races this render.
    struct Temporary {
      std::filesystem::path file;
      ~Temporary() { if (!file.empty()) DeleteFileW(file.c_str()); }
    } temp{freej_edit::win::reserve(output, false, L".mkv")};
    if (temp.file.empty()) throw std::runtime_error("cannot create temporary movie");
    freej_edit::render(project, temp.file, {}, flags & FREEJ_H264 ?
        freej_edit::DeliveryPreset::h264 : freej_edit::DeliveryPreset::reference,gpu.file);
    if (freej_edit::win::publish(temp.file, output) < 0)
      throw std::runtime_error("cannot publish new project movie");
    temp.file.clear();
    return FREEJ_OK;
  });
}

int freej_frames(const char *script, int width, int height, int fps, int frames,
                 freej_frame_fn receive, void *user) {
  return guarded([&] {
    auto output = settings(width, height, fps, frames);
    if (!receive) throw std::invalid_argument("expected a frame callback");
    std::vector<uint8_t> pixels(size_t(width) * height * 4);
    bool stopped = false;
    run(script, &output, [&](SDL_Surface &canvas, int index) {
      if (!SDL_ConvertPixels(width, height, canvas.format, canvas.pixels, canvas.pitch,
                             SDL_PIXELFORMAT_RGBA32, pixels.data(), width * 4))
        throw std::runtime_error(SDL_GetError());
      stopped = receive(pixels.data(), width, height, index, user) != 0;
      return !stopped;
    });
    return stopped ? FREEJ_STOPPED : FREEJ_OK;
  });
}

const char *freej_error() { return message; }

int freej_shutdown() {
  return guarded([] {
    if (runtime == Runtime::ready) JS_ShutDown();
    runtime = Runtime::closed;
    return FREEJ_OK;
  });
}
