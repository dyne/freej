#pragma once

#include <SDL3/SDL_rect.h>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string_view>
#include <memory>
#include <optional>
#include <vector>

struct SDL_Surface;
struct SDL_Window;

#ifdef _WIN32
namespace freej_windows { class Presenter; }
#endif

namespace freej_show {

// Return the actual window and letterbox geometry for playback diagnostics.
struct Presentation {
  int width, height;
  SDL_Rect destination;
};
Presentation present_canvas(SDL_Window &, SDL_Surface &, std::optional<std::uint64_t> source_frame = {});

enum class MonitorMode { off, render, live };
MonitorMode monitor_mode(std::string_view value);

struct ShowExport {
  std::filesystem::path destination;
  int width = 0, height = 0;
  int fps_num = 0, fps_den = 1;
  int frames = 0;
  std::vector<int> preview;
  MonitorMode monitor = MonitorMode::off;
  bool realtime = false;
  bool h264 = false;
};

class ShowWriter {
public:
  explicit ShowWriter(const ShowExport &);
  ~ShowWriter();
  void write(SDL_Surface &, int frame);
  void finish();
private:
  struct State;
  std::unique_ptr<State> state_;
};

// A secondary consumer of indexed pictures. No access to the script clock,
// frame index selection, decoder or file writer.
class Monitor {
public:
  Monitor(MonitorMode mode, int width, int height, double fps);
  ~Monitor();
  Monitor(const Monitor &) = delete;
  Monitor &operator=(const Monitor &) = delete;
  bool active() const { return window_ != nullptr; }
  void present(SDL_Surface &canvas, std::int64_t index);
private:
  void close();
#ifdef _WIN32
  std::unique_ptr<freej_windows::Presenter> presenter_;
#endif
  SDL_Window *window_ = nullptr;
  std::chrono::steady_clock::time_point start_;
  double fps_ = 0;
};

// Live output is timestamped at presentation. Its writer never participates
// in indexed sampling and only publishes on a successful finish.
class LiveRecording {
public:
  explicit LiveRecording(std::filesystem::path destination);
  void capture(SDL_Surface &canvas, double fps);
  void finish();
private:
  std::filesystem::path path_;
  std::unique_ptr<ShowWriter> writer_;
  std::chrono::steady_clock::time_point start_;
  int last_ = -1;
  bool failed_ = false;
};

}
