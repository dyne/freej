#pragma once

#include <filesystem>
#include <memory>
#include <vector>

struct SDL_Surface;

namespace freej_windows {

struct ShowExport {
  std::filesystem::path destination;
  int width = 0, height = 0;
  int fps_num = 0, fps_den = 1;
  int frames = 0;
  std::vector<int> preview;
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

}
