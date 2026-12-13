#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

#include <SDL3_image/SDL_image.h>
#include <mixer.h>
#ifndef FREEJ_PORTABLE_MIXER_TEST
#include <blitter.h>
#include <layer.h>
#include <soft_screen.h>
#include "sdl_pixels.h"
#else
static SDL_PixelFormat freej_pixel_format() { return freej_mixer::pixel_format(); }
#endif

namespace {
constexpr int width = 6, height = 4;
constexpr uint32_t red = 0xffff0000, blue = 0xff0000ff;
constexpr uint32_t guard = 0x19a7c35e;
void require(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}
using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;

// Supply CPU frames without starting producers, scripts, devices or a window.
// Every placement and draw still goes through the original production Blitter.
struct Frame
#ifndef FREEJ_PORTABLE_MIXER_TEST
    : Layer
#endif
{
#ifdef FREEJ_PORTABLE_MIXER_TEST
  struct { int w, h, bytewidth, bytesize; } geo;
#endif
  std::vector<uint32_t> pixels;
  Frame(int w, int h, uint32_t color) : pixels((w + 2) * h, guard) {
#ifndef FREEJ_PORTABLE_MIXER_TEST
    geo.init(w, h, 32);
#else
    geo.w = w;
    geo.h = h;
#endif
    geo.bytewidth = (w + 2) * 4;
    geo.bytesize = geo.bytewidth * h;
    for (int y = 0; y < h; ++y)
      std::fill_n(pixels.data() + y * (w + 2), w, color);
#ifndef FREEJ_PORTABLE_MIXER_TEST
    blitter = new Blitter;
    setup_linear_blits(blitter);
    setup_sdl_blits(blitter);
#endif
  }
#ifndef FREEJ_PORTABLE_MIXER_TEST
  void *feed() override { return pixels.data(); }
#endif
  freej_mixer::Frame view() { return {pixels.data(), geo.w, geo.h, geo.bytewidth}; }
  void check_padding() const {
    for (int y = 0; y < geo.h; ++y)
      require(pixels[y * (geo.w + 2) + geo.w] == guard &&
              pixels[y * (geo.w + 2) + geo.w + 1] == guard, "source padding changed");
  }
};

struct Canvas {
  // Linear Blitter explicitly uses viewport width as its destination stride.
  // SDL cases additionally exercise padded destination surfaces.
  int stride;
#ifndef FREEJ_PORTABLE_MIXER_TEST
  SoftScreen viewport;
#else
  freej_mixer::Renderer renderer;
#endif
  std::vector<uint32_t> pixels;
  Surface surface;
  explicit Canvas(bool padded) : stride(width + (padded ? 2 : 0)),
      pixels(stride * height, guard),
      surface(SDL_CreateSurfaceFrom(width, height, freej_pixel_format(), pixels.data(), stride * 4),
              SDL_DestroySurface) {
    require(bool(surface), "create target surface");
#ifndef FREEJ_PORTABLE_MIXER_TEST
    viewport.geo.init(width, height, 32);
#endif
    for (int y = 0; y < height; ++y)
      std::fill_n(pixels.data() + y * stride, width, red);
  }
  void draw(Frame &frame, const char *operation, SDL_Rect box, LayoutFit fit, uint8_t opacity) {
#ifdef FREEJ_PORTABLE_MIXER_TEST
    using Op = freej_mixer::Operation;
    const Op op = std::strcmp(operation, "RGB") == 0 ? Op::rgb :
                  std::strcmp(operation, "NEG") == 0 ? Op::negative :
                  std::strcmp(operation, "SRCALPHA") == 0 ? Op::source_alpha : Op::sdl;
    const freej_mixer::Draw draw{frame.view(), box, fit, opacity, op};
    const char *error = renderer.render(surface.get(), std::span(&draw, 1));
    require(!error, error ? error : "portable draw");
#else
    int index = 0;
    auto *blit = static_cast<Blit *>(frame.blitter->blitlist.search(operation, &index));
    require(blit, "find production blit");
    frame.current_blit = blit;
    frame.need_crop = true;
    frame.blitter->set_placement(box, fit, opacity);
    void *input = frame.pixels.data();
    require(frame.blitter->prepare_frame(&frame, &viewport, nullptr, input), "prepare original frame");
    if (blit->lay_height) {
      if (blit->type == Blit::SDL) {
        const char *error = frame.blitter->draw_sdl(*blit, input, surface.get());
        require(!error, error ? error : "SDL draw");
      } else {
        require(stride == width, "linear target must be tightly packed");
        frame.blitter->draw_linear(*blit, input, pixels.data());
      }
    }
#endif
    frame.check_padding();
    for (int y = 0; y < height; ++y)
      for (int x = width; x < stride; ++x)
        require(pixels[y * stride + x] == guard, "target padding changed");
  }
  uint32_t at(int x, int y) const { return pixels[y * stride + x]; }
  void emit(std::ofstream &out, const std::string &name) const {
    out << name << ' ';
    // Normalize visible pixels to R,G,B,A, independent of host byte order/pitch.
    for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
      const auto p = at(x, y);
      char bytes[9];
      std::snprintf(bytes, sizeof(bytes), "%02x%02x%02x%02x",
                    unsigned(p >> 16 & 255), unsigned(p >> 8 & 255),
                    unsigned(p & 255), unsigned(p >> 24));
      out << bytes;
    }
    out << '\n';
  }
};

void run(const char *png, const char *capture) {
  Surface loaded(IMG_Load(png), SDL_DestroySurface);
  require(bool(loaded), "load generated asymmetric PNG");
  Surface converted(SDL_ConvertSurface(loaded.get(), freej_pixel_format()), SDL_DestroySurface);
  require(converted && converted->w == 3 && converted->h == 2, "convert PNG to native pixels");
  Frame overlay(3, 2, 0);
  for (int y = 0; y < 2; ++y)
    std::memcpy(overlay.pixels.data() + y * 5,
        static_cast<const char *>(converted->pixels) + y * converted->pitch, 3 * 4);
  Frame movie(4, 2, blue), base(width, height, red);
  std::ofstream out(capture, std::ios::binary);
  require(bool(out), "open normalized capture");

  for (const char *op : {"SDL", "RGB", "NEG"}) for (uint8_t opacity : {0, 128, 255}) {
    Canvas canvas(std::strcmp(op, "SDL") == 0);
    canvas.draw(movie, op, {1, 1, 4, 2}, LayoutFit::contain, opacity);
    require(canvas.at(0, 0) == red && canvas.at(5, 3) == red, "placement paints outside box");
    if (opacity == 0) require(canvas.at(1, 1) == red, "zero opacity endpoint");
    if (opacity == 255)
      require(canvas.at(1, 1) == (std::strcmp(op, "NEG") == 0 ? ~blue : blue), "full opacity endpoint");
    if (opacity == 128)
      require(canvas.at(1, 1) == (std::strcmp(op, "NEG") == 0 ? 0x7fff8000u : 0xff7f0080u),
              "hand-checked midpoint, including NEG alpha byte");
    canvas.emit(out, std::string(op) + "-" + std::to_string(opacity));
  }
  for (uint8_t opacity : {0, 128, 255}) {
    Canvas canvas(true);
    canvas.draw(overlay, "SRCALPHA", {1, 1, 3, 2}, LayoutFit::contain, opacity);
    require(canvas.at(2, 1) == red, "transparent PNG pixel changed background");
    if (opacity == 0) require(canvas.at(1, 1) == red, "zero PNG opacity endpoint");
    if (opacity == 255) require(canvas.at(1, 1) == 0xff00ff00u, "opaque PNG endpoint");
    canvas.emit(out, "SRCALPHA-" + std::to_string(opacity));
  }
  struct Placement { const char *name; SDL_Rect box; LayoutFit fit; };
  for (const auto &p : {Placement{"contain", {1, 0, 4, 4}, LayoutFit::contain},
                         {"cover", {2, 0, 2, 4}, LayoutFit::cover},
                         {"stretch", {0, 0, 3, 4}, LayoutFit::stretch},
                         {"clip", {-1, -1, 4, 2}, LayoutFit::stretch},
                         {"outside", {7, 0, 4, 2}, LayoutFit::contain}}) {
    Canvas canvas(true);
    canvas.draw(movie, "SDL", p.box, p.fit, 255);
    if (std::strcmp(p.name, "contain") == 0)
      require(canvas.at(1, 0) == red && canvas.at(1, 1) == blue && canvas.at(4, 2) == blue &&
              canvas.at(1, 3) == red, "contain aspect-ratio endpoints");
    if (std::strcmp(p.name, "clip") == 0)
      require(canvas.at(0, 0) == blue && canvas.at(2, 0) == blue && canvas.at(3, 0) == red &&
              canvas.at(0, 1) == red, "negative placement clipping endpoints");
    canvas.emit(out, p.name);
  }
  Canvas ordered(true), reversed(true);
  ordered.draw(base, "SDL", {0, 0, width, height}, LayoutFit::stretch, 255);
  ordered.draw(movie, "SDL", {1, 1, 4, 2}, LayoutFit::contain, 255);
  reversed.draw(movie, "SDL", {1, 1, 4, 2}, LayoutFit::contain, 255);
  reversed.draw(base, "SDL", {0, 0, width, height}, LayoutFit::stretch, 255);
  require(ordered.at(1, 1) == blue && reversed.at(1, 1) == red,
          "deliberate layer reversal must change the expected overlap pixel");
  ordered.emit(out, "ordered");
  reversed.emit(out, "reversed");
  out.close();
  require(bool(out), "write normalized capture");

  Canvas three(true);
#ifdef FREEJ_PORTABLE_MIXER_TEST
  const freej_mixer::Draw draws[] = {
    {base.view(), {0, 0, width, height}, LayoutFit::stretch},
    {movie.view(), {4, 0, 2, 4}, LayoutFit::stretch},
    {overlay.view(), {1, 1, 3, 2}, LayoutFit::contain, 255, freej_mixer::Operation::source_alpha}};
  const char *error = three.renderer.render(three.surface.get(), draws);
  require(!error, error ? error : "ordered base/movie/PNG");
#else
  three.draw(base, "SDL", {0, 0, width, height}, LayoutFit::stretch, 255);
  three.draw(movie, "SDL", {4, 0, 2, 4}, LayoutFit::stretch, 255);
  three.draw(overlay, "SRCALPHA", {1, 1, 3, 2}, LayoutFit::contain, 255);
#endif
  base.check_padding(); movie.check_padding(); overlay.check_padding();
  for (int y = 0; y < height; ++y)
    for (int x = width; x < three.stride; ++x)
      require(three.pixels[y * three.stride + x] == guard, "ordered target padding changed");
  std::ofstream ordered_capture(std::string(capture) + ".ordered", std::ios::binary);
  three.emit(ordered_capture, "ordered-three");
  ordered_capture.close();
  require(bool(ordered_capture), "write ordered triple capture");
}
}

int main(int argc, char **argv) {
  try {
    require(argc == 3, "usage: mixer-reference-driver overlay.png capture.txt");
    require(SDL_Init(0), "initialize SDL CPU operations");
    run(argv[1], argv[2]);
    SDL_Quit();
    return 0;
  } catch (const std::exception &error) {
    std::fprintf(stderr, "mixer-reference: %s (SDL: %s)\n", error.what(), SDL_GetError());
    SDL_Quit();
    return 1;
  }
}
