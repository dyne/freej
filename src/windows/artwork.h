#pragma once

#include <config.h>
#include "vector_painter.h"
#include <mixer.h>
#ifdef WITH_LUNASVG
#include "svg_document.h"
#endif
#include <string>

namespace freej_windows {

using CairoSurface = std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)>;

class Drawing {
public:
  Drawing(int width, int height);
  CairoSurface copy() const;
  /// Prepare callback storage; only a first whole-surface clear may omit the copy.
  CairoSurface prepare(bool clear_first) const;
  cairo_surface_t *surface() const { return published_.get(); }
  /// A callback without operations resets the immediate painter without publishing pixels.
  void publish(CairoSurface surface);
  VectorPainter &paint();
  void changed() { dirty_ = true; }
  void print(std::string_view text);
  std::pair<int, int> measure(std::string_view text) const;
  freej_mixer::Frame frame();
  std::string font = "Segoe UI";
  double font_size = 24;
  std::uint32_t ink = 0xffffffff;
  bool active = false;
private:
  CairoSurface published_;
  std::unique_ptr<VectorPainter> painter_;
  std::vector<std::uint32_t> straight_;
  bool dirty_ = true;
};

#ifdef WITH_LUNASVG
class SvgArtwork {
public:
  SvgArtwork(int width, int height) : target{width, height, freej::SvgDocument::Fit::Contain} {}
  bool open(const char *file);
  bool load_svg(std::string_view xml) {
    if (!document_.load(xml)) return false;
    open_ = true;
    return true;
  }
  void close() { open_ = false; rendered_.reset(); }
  template<typename Operation> void with_svg_document(Operation operation) { if (open_) operation(document_); }
  std::shared_ptr<const freej::SvgDocument::Frame> render_element(freej::SvgDocument::Handle part,
      freej::SvgDocument::Target size) { return open_ ? document_.renderElement(part, size) : nullptr; }
  freej_mixer::Frame frame();
  const freej::SvgDocument::Target target;
private:
  freej::SvgDocument document_;
  bool open_ = false;
  std::shared_ptr<const freej::SvgDocument::Frame> rendered_;
  std::vector<std::uint32_t> straight_;
};
#endif
}
