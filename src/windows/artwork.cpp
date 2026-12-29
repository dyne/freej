#include "artwork.h"
#include "../engine/frame_diagnostics.h"
#include "../engine/vector_diagnostics.h"
#include "rgba_pixels.h"
#include "svg_pixels.h"
#include <filesystem>
#include <algorithm>
#include <cmath>
#include <fstream>
#include <stdexcept>

namespace freej_windows {
namespace {
CairoSurface create_surface(int width, int height) {
  CairoSurface surface(cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height), cairo_surface_destroy);
  if (cairo_surface_status(surface.get()) != CAIRO_STATUS_SUCCESS)
    throw std::runtime_error("cannot allocate drawing surface");
  return surface;
}
void select_font(cairo_t *cr, const std::string &font, double size) {
  cairo_select_font_face(cr, font.c_str(), CAIRO_FONT_SLANT_NORMAL, CAIRO_FONT_WEIGHT_NORMAL);
  cairo_set_font_size(cr, size);
}

struct TextBounds {
  double left, baseline;
  int width, height;
};
TextBounds text_bounds(cairo_t *cr, const std::string &text) {
  cairo_text_extents_t extents{};
  cairo_font_extents_t font{};
  cairo_text_extents(cr, text.c_str(), &extents);
  cairo_font_extents(cr, &font);
  const double left = std::min(0.0, std::floor(extents.x_bearing));
  const double right = std::max({1.0, extents.x_advance, extents.x_bearing + extents.width});
  const double baseline = std::ceil(std::max(font.ascent, -extents.y_bearing));
  const double width = std::ceil(right - left);
  const double height = baseline + std::ceil(std::max(font.descent, extents.y_bearing + extents.height));
  if (cairo_status(cr) != CAIRO_STATUS_SUCCESS || width > 4096 || height > 4096)
    throw std::runtime_error("text cannot be rendered within 4096 by 4096 pixels");
  return {left, baseline, static_cast<int>(width), std::max(1, static_cast<int>(height))};
}
}

Drawing::Drawing(int width, int height) : published_(create_surface(width, height)) {}

CairoSurface Drawing::copy() const {
  auto *original = published_.get();
  auto copy = create_surface(cairo_image_surface_get_width(original), cairo_image_surface_get_height(original));
  VectorPainter painter(copy.get());
  auto *cr = painter.context();
  cairo_set_source_surface(cr, original, 0, 0);
  cairo_paint(cr);
  if (!painter.ok()) throw std::runtime_error("cannot copy drawing surface");
  return copy;
}

CairoSurface Drawing::prepare(bool clear_first) const {
  if (!clear_first) return copy();
  return create_surface(cairo_image_surface_get_width(published_.get()),
                        cairo_image_surface_get_height(published_.get()));
}

void Drawing::publish(CairoSurface surface) {
  painter_.reset();
  if (surface) {
    published_ = std::move(surface);
    dirty_ = true;
  }
}

VectorPainter &Drawing::paint() {
  if (!painter_) painter_ = std::make_unique<VectorPainter>(published_.get());
  return *painter_;
}

std::pair<int, int> Drawing::measure(std::string_view text) const {
  VectorPainter measurement(published_.get());
  select_font(measurement.context(), font, font_size);
  const auto bounds = text_bounds(measurement.context(), std::string(text));
  return {bounds.width, bounds.height};
}

void Drawing::print(std::string_view input) {
  const std::string text(input);
  VectorPainter measurement(published_.get());
  select_font(measurement.context(), font, font_size);
  const auto bounds = text_bounds(measurement.context(), text);
  auto surface = create_surface(bounds.width, bounds.height);
  VectorPainter painter(surface.get());
  select_font(painter.context(), font, font_size);
  freej_engine::observation::apply_vector_command(painter, {VectorOp::color, {static_cast<double>(ink)}, 1});
  cairo_move_to(painter.context(), -bounds.left, bounds.baseline);
  cairo_show_text(painter.context(), text.c_str());
  if (!painter.ok()) throw std::runtime_error("cannot draw text");
  publish(std::move(surface));
}

freej_mixer::Frame Drawing::frame() {
  auto *surface = published_.get();
  const int width = cairo_image_surface_get_width(surface);
  const int height = cairo_image_surface_get_height(surface);
  if (dirty_) {
    freej_engine::observation::Phase converting(freej_engine::observation::Stage::conversion);
    cairo_surface_flush(surface);
    const auto *pixels = cairo_image_surface_get_data(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    const auto size = std::size_t(width) * height;
    if (size > straight_.capacity()) converting.count(freej_engine::observation::Counter::allocations, 1);
    converting.count(freej_engine::observation::Counter::bytes, size*4);
    straight_.resize(size);
    for (int y = 0; y < height; ++y) {
      auto *row = reinterpret_cast<const std::uint32_t *>(pixels + std::size_t(y) * stride);
      for (int x = 0; x < width; ++x)
        straight_[std::size_t(y) * width + x] = freej_pixels::unassociate(row[x]);
    }
    dirty_ = false;
  }
  return {straight_.data(), width, height, width * 4};
}

#ifdef WITH_LUNASVG
bool SvgArtwork::open(const char *file) {
  std::ifstream input(std::filesystem::u8path(file), std::ios::binary | std::ios::ate);
  const auto size = input.tellg();
  if (size <= 0 || static_cast<std::uintmax_t>(size) > freej::SvgDocument::maxXmlBytes) return false;
  std::string xml(static_cast<std::size_t>(size), '\0');
  input.seekg(0);
  return bool(input.read(xml.data(), size)) && load_svg(xml);
}

freej_mixer::Frame SvgArtwork::frame() {
  if (!open_) return {};
  auto rendered = document_.render(target);
  if (!rendered) return {};
  if (rendered != rendered_) {
    straight_.resize(std::size_t(rendered->width) * rendered->height);
    for (int y = 0; y < rendered->height; ++y)
      for (int x = 0; x < rendered->width; ++x)
        straight_[std::size_t(y) * rendered->width + x] =
          freej_pixels::unpack_rgba(rendered->pixels.data() + std::size_t(y) * rendered->stride + x * 4);
    rendered_ = std::move(rendered);
  }
  return {straight_.data(), rendered_->width, rendered_->height, rendered_->width * 4};
}
#endif
}
