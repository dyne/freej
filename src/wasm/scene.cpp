// WASI scene reactor. The host supplies source text, time, and pointer input.
#include "frei0r_pixels.h"
#include "engine/frei0r_effect_audit.h"
#include "engine/linear_blend.h"
#include "engine/portable_operations.h"
#include "rgba_pixels.h"
#include "scene_svg.h"
#include "svg_raster_js.h"
#include "vector_painter.js.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <new>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include <frei0r/bundle.h>
#include <jsapi.h>
#include <js/Array.h>
#include <js/CallArgs.h>
#include <js/CharacterEncoding.h>
#include <js/CompilationAndEvaluation.h>
#include <js/CompileOptions.h>
#include <js/Conversions.h>
#include <js/Exception.h>
#include <js/GlobalObject.h>
#include <js/Initialization.h>
#include <js/Realm.h>
#include <js/SourceText.h>
#include <js/String.h>
#include <mozilla/ScopeExit.h>

namespace {

constexpr uint32_t max_nodes = 16;
constexpr uint32_t max_source_bytes = 2 * 1024 * 1024;
constexpr size_t hd_engine_reserve = 48 * 1024 * 1024;
constexpr uint32_t wasm_page_bytes = 65536;
constexpr char hd_budget_error[] = "HD scene exceeds its WASM memory budget";
uint32_t hd_memory_limit = 0;
bool hd_growth_denied = false;
size_t hd_probed_arena_bytes = 0;
// Private little-endian bridge. See website/live/frame-graph.mjs for the reader.
constexpr uint32_t graph_version = 11, graph_color = 8, graph_transition = 9, graph_checker = 10, graph_solid = 11,
                   graph_gaussian = 12, graph_convolution = 13, graph_glow = 14, graph_svg_place = 15,
                   graph_exact_filter = 16;
constexpr uint32_t graph_header_words = 5, graph_node_words = 9;
const JSClass global_class = {"FreeJScene", JSCLASS_GLOBAL_FLAGS, &JS::DefaultGlobalClassOps};

struct Clip {
  uint32_t left = 0, top = 0, right = 0, bottom = 0;
};

struct Transition {
  freej_ops::Operation operation;
  unsigned progress;
  uint32_t matte;
};

struct Layer {
  std::vector<uint32_t> pixels;
  std::span<uint32_t> reserved;
  std::shared_ptr<const freej::SceneSvgAssets::Raster> svg;
  std::optional<freej_svg::Placement> svgPlacement;
  uint32_t background = 0, foreground = 0;
  double opacity = 1;
  freej_ops::LinearBlend blend = freej_ops::LinearBlend::none;
  Clip clip;
  std::optional<std::array<int, 8>> color;
  std::optional<Transition> transition;
  std::optional<freej_ops::Generator> generator;
  std::optional<freej_ops::Convolution> convolution;
  std::optional<freej_ops::Glow> glow;
  freej_ops::Operation exactFilter{};
  unsigned radius = 0;
  bool materialized = false;

  bool spatial() const { return radius || convolution || glow || exactFilter != freej_ops::Operation{}; }
  std::span<const uint32_t> words() const {
    if (svg) return svg->words;
    if (!reserved.empty()) return reserved;
    return pixels;
  }
  void reserve(size_t count) { if (reserved.empty()) pixels.reserve(count); }
  std::span<uint32_t> output(size_t count) {
    if (!reserved.empty()) return reserved;
    pixels.resize(count);
    return pixels;
  }

  uint32_t dependencies() const {
    if (materialized || generator) return 0;
    auto inputs = 1u << (foreground - 1);
    if (!color && !spatial() && !svgPlacement) inputs |= 1u << (background - 1);
    if (transition && transition->matte) inputs |= 1u << (transition->matte - 1);
    return inputs;
  }
};

bool list(JSContext *cx, JS::HandleValue value, JS::MutableHandleObject object, uint32_t &size) {
  bool array;
  if (!value.isObject() || !JS::IsArrayObject(cx, value, &array) || !array) return false;
  object.set(&value.toObject());
  return JS::GetArrayLength(cx, object, &size);
}

std::string string(JSContext *cx, JS::HandleValue value) {
  if (!value.isString()) return {};
  JS::RootedString arg(cx, value.toString());
  auto utf8 = JS_EncodeStringToUTF8(cx, arg);
  return utf8 ? std::string(utf8.get()) : std::string{};
}

std::string_view operation_name(JSContext *cx, JS::HandleValue value, std::array<char, 32> &name) {
  if (!value.isString()) return {};
  const auto length = JS_GetStringLength(value.toString());
  if (!length || length > name.size()) return {};
  std::array<char16_t, 32> chars;
  if (!JS::CopyStringChars(cx, chars.data(), value.toString(), length)) return {};
  for (size_t i = 0; i < length; ++i) {
    if (!chars[i] || chars[i] > 127) return {};
    name[i] = char(chars[i]);
  }
  return {name.data(), length};
}

bool unit(JS::HandleValue value, double &out) {
  if (!value.isNumber()) return false;
  out = value.toNumber();
  return freej_ops::unit(out);
}

bool integer(JS::HandleValue value, int32_t &out) {
  if (!value.isNumber()) return false;
  const double number = value.toNumber();
  using Range = std::numeric_limits<int32_t>;
  if (!freej_ops::in_range(number, Range::min(), Range::max()) || std::trunc(number) != number)
    return false;
  out = int32_t(number);
  return true;
}

struct Effect {
  const f0r_plugin_descriptor_t *plugin = nullptr;
  f0r_instance_t instance = nullptr;
  void reset() {
    if (instance) plugin->destruct(instance);
    instance = nullptr;
    plugin = nullptr;
  }
};

struct FreeAllocation {
  void operator()(void *data) const { std::free(data); }
};

struct HdBuffers {
  static constexpr size_t surface_count = max_nodes + 2;
  std::array<std::unique_ptr<uint32_t, FreeAllocation>, surface_count> surfaces;
  std::unique_ptr<char, FreeAllocation> input;

  bool reserve(size_t surface_bytes) {
    // Keep individual requests at surface size so a resize can reuse free
    // regions on either side of the engine's persistent data.
    for (auto &surface : surfaces) {
      surface.reset(static_cast<uint32_t *>(std::malloc(surface_bytes)));
      if (!surface) return false;
    }
    input.reset(static_cast<char *>(std::malloc(max_source_bytes)));
    return bool(input);
  }
};

struct Scene {
  const uint32_t width, height, size;
  JSContext *cx;
  JS::PersistentRootedObject global;
  JS::PersistentRootedValue render;
  freej::SceneSvgAssets svg;
  std::array<Layer, max_nodes> layers;
  std::array<std::vector<uint32_t>, 3> filter_inputs;
  std::vector<uint32_t> spatial_scratch;
  std::array<Effect, max_nodes> instances;
  std::vector<const f0r_plugin_descriptor_t *> initialized;
  std::vector<uint8_t> rgba;
  std::array<uint32_t, graph_header_words + max_nodes * graph_node_words> descriptor;
  std::string source, error;
  HdBuffers hd_buffers;
  uint32_t source_length = 0;
  uint32_t nodes = 0, effects = 0, rendered = 0, plugin_updates = 0;
  bool active = false, failed = false, recording = false, packed = false, substitute = false;
  double time = 0;

  Scene(JSContext *context, uint32_t w, uint32_t h, HdBuffers storage)
      : width(w), height(h), size(w * h), cx(context), global(context), render(context),
        svg({int(w), int(h), freej::SvgDocument::Fit::Contain}), rgba(storage.input ? 0 : size * 4),
        hd_buffers(std::move(storage)) {
    if (hd()) {
      error.reserve(3 * 1024);
      for (size_t i = 0; i < layers.size(); ++i)
        layers[i].reserved = std::span(hd_buffers.surfaces[i].get(), size);
    }
  }

  bool hd() const { return bool(hd_buffers.input); }
  uint32_t *scratch() {
    return hd() ? hd_buffers.surfaces[max_nodes].get() : spatial_scratch.data();
  }
  uint8_t *packed_pixels() {
    return hd() ? reinterpret_cast<uint8_t *>(hd_buffers.surfaces[max_nodes + 1].get()) : rgba.data();
  }
  char *source_data() {
    return hd() ? hd_buffers.input.get() : source.data();
  }
  void clear_source() {
    source_length = 0;
    source.clear();
  }

  ~Scene() {
    for (auto &effect : instances) effect.reset();
    for (const auto *plugin : initialized) plugin->deinit();
    render.reset();
    global.reset();
    JS_DestroyContext(cx);
  }

  bool fail(const char *text) {
    failed = true;
    if (!JS_IsExceptionPending(cx)) JS_ReportErrorASCII(cx, "%s", text);
    return false;
  }

  void read_error() {
    if (hd_growth_denied) {
      JS_ClearPendingException(cx);
      return;
    }
    JS::RootedValue exception(cx);
    if (!JS_GetPendingException(cx, &exception)) return;
    JS_ClearPendingException(cx);
    JS::RootedString message(cx, JS::ToString(cx, exception));
    if (message && (!hd() || JS_GetStringLength(message) <= 1024)) {
      auto utf8 = JS_EncodeStringToUTF8(cx, message);
      if (utf8) error = utf8.get();
    }
    JS_ClearPendingException(cx);
  }

  uint32_t layer_id(JS::HandleValue handle) const {
    if (!handle.isInt32()) return 0;
    const auto id = handle.toInt32();
    return id > 0 && uint32_t(id) <= nodes ? uint32_t(id) : 0;
  }

  uint32_t placed_svg_pixel(const Layer &layer, uint32_t x, uint32_t y) const {
    const auto &place = *layer.svgPlacement;
    const auto box = place.visible(width, height);
    if (int(x) < box.left || int(x) >= box.right || int(y) < box.top || int(y) >= box.bottom) return 0;
    const auto src = place.source(x, y, width, height);
    return place.modulate(layers[layer.foreground - 1].words()[src.y * width + src.x]);
  }

  std::span<const uint32_t> materialize(uint32_t id) {
    auto &layer = layers[id - 1];
    if (!layer.materialized) {
      auto pixels = layer.output(size);
      if (layer.svgPlacement) {
        for (uint32_t y = 0; y < height; ++y)
          for (uint32_t x = 0; x < width; ++x)
            pixels[y * width + x] = placed_svg_pixel(layer, x, y);
      } else if (layer.generator) {
        for (uint32_t y = 0; y < height; ++y)
          for (uint32_t x = 0; x < width; ++x)
            pixels[y * width + x] = layer.generator->pixel(x, y);
      } else if (layer.transition) {
        const auto [operation, progress, matte] = *layer.transition;
        if (!progress || progress == freej_ops::transition_end) {
          const auto &endpoint = materialize(progress ? layer.foreground : layer.background);
          std::copy(endpoint.begin(), endpoint.end(), pixels.begin());
        } else {
          const auto &first = materialize(layer.background);
          const auto &second = materialize(layer.foreground);
          const auto *mask = matte ? materialize(matte).data() : nullptr;
          for (uint32_t y = 0; y < height; ++y)
            for (uint32_t x = 0; x < width; ++x) {
              const auto i = y * width + x;
              pixels[i] = freej_ops::transition_pixel(operation, progress, width, height, x, y,
                                                           first[i], second[i], mask ? mask[i] : 0);
            }
        }
      } else if (layer.radius) {
        const auto &source = materialize(layer.foreground);
        freej_ops::gaussian_axis(source.data(), scratch(), width, height, layer.radius, false);
        freej_ops::gaussian_axis(scratch(), pixels.data(), width, height, layer.radius, true);
      } else if (layer.convolution) {
        const auto &source = materialize(layer.foreground);
        freej_ops::convolve(source.data(), pixels.data(), width, height, *layer.convolution);
      } else if (layer.exactFilter != freej_ops::Operation{}) {
        const auto &source = materialize(layer.foreground);
        freej_ops::exact_filter_pixels(layer.exactFilter, source.data(), pixels.data(), width, height);
      } else if (layer.glow) {
        const auto &source = materialize(layer.foreground);
        freej_ops::glow_pixels(source.data(), scratch(), pixels.data(), width, height, *layer.glow);
      } else if (layer.color) {
        const auto &foreground = materialize(layer.foreground);
        std::transform(foreground.begin(), foreground.end(), pixels.begin(),
                       [&](uint32_t word) { return freej_ops::color_pixel(word, *layer.color); });
      } else {
        const auto &foreground = materialize(layer.foreground);
        const auto &background = materialize(layer.background);
        std::copy(background.begin(), background.end(), pixels.begin());
        if (layer.blend == freej_ops::LinearBlend::none) {
          for (uint32_t i = 0; i < size; ++i)
            freej_pixels::straight_over(pixels[i], freej_ops::opacity_alpha(foreground[i], layer.opacity));
        } else {
          for (uint32_t y = layer.clip.top; y < layer.clip.bottom; ++y)
            for (uint32_t x = layer.clip.left; x < layer.clip.right; ++x) {
              const auto i = y * width + x;
              pixels[i] = freej_ops::linear_blend(layer.blend, foreground[i], background[i],
                                                        uint8_t(layer.opacity));
            }
        }
      }
      layer.materialized = true;
    }
    return layer.words();
  }

  // Replay the reachable pure nodes one pixel at a time into the output
  // allocated at scene creation. Neighborhood passes use the storage reserved
  // while recording, and the remaining pure nodes use fixed stack scratch.
  void pack_recorded() {
    auto *output = packed_pixels();
    uint32_t reachable = 1u << (rendered - 1);
    for (uint32_t id = rendered; id > 0; --id) {
      if (!(reachable & (1u << (id - 1)))) continue;
      const auto &layer = layers[id - 1];
      if (layer.spatial()) materialize(id);
      else reachable |= layer.dependencies();
    }

    std::array<uint32_t, max_nodes> order;
    std::array<std::array<uint32_t, 256>, max_nodes> alpha;
    unsigned count = 0;
    for (unsigned index = 0; index < rendered; ++index) {
      if (!(reachable & (1u << index))) continue;
      order[count++] = index;
      const auto &layer = layers[index];
      if (!layer.materialized && !layer.generator && !layer.color && !layer.transition && !layer.svgPlacement &&
          layer.blend == freej_ops::LinearBlend::none)
        for (uint32_t a = 0; a < 256; ++a)
          alpha[index][a] = freej_ops::opacity_alpha(a << 24, layer.opacity);
    }

    std::array<uint32_t, max_nodes> value;
    for (uint32_t y = 0; y < height; ++y) {
      for (uint32_t x = 0; x < width; ++x) {
        const auto pixel = y * width + x;
        for (unsigned step = 0; step < count; ++step) {
          const auto index = order[step];
          const auto &layer = layers[index];
          if (layer.materialized) {
            value[index] = layer.words()[pixel];
            continue;
          }
          if (layer.generator) {
            value[index] = layer.generator->pixel(x, y);
            continue;
          }
          if (layer.svgPlacement) {
            value[index] = placed_svg_pixel(layer, x, y);
            continue;
          }
          const auto foreground = value[layer.foreground - 1];
          if (layer.color) {
            value[index] = freej_ops::color_pixel(foreground, *layer.color);
            continue;
          }
          auto background = value[layer.background - 1];
          if (layer.transition) {
            const auto [operation, progress, matte] = *layer.transition;
            background = freej_ops::transition_pixel(operation, progress, width, height, x, y,
                                                    background, foreground, matte ? value[matte - 1] : 0);
          } else if (layer.blend == freej_ops::LinearBlend::none) {
            const auto adjusted = (foreground & 0x00ffffff) | alpha[index][foreground >> 24];
            freej_pixels::straight_over(background, adjusted);
          } else if (x >= layer.clip.left && x < layer.clip.right &&
                     y >= layer.clip.top && y < layer.clip.bottom) {
            background = freej_ops::linear_blend(layer.blend, foreground, background, uint8_t(layer.opacity));
          }
          value[index] = background;
        }
        freej_pixels::pack_rgba(output + pixel * 4, value[rendered - 1]);
      }
    }
  }

  const uint8_t *frame_pixels() {
    if (!rendered) return nullptr;
    if (!packed) {
      const auto &layer = layers[rendered - 1];
      if (layer.materialized) {
        const auto words = layer.words();
        auto *output = packed_pixels();
        for (uint32_t i = 0; i < size; ++i)
          freej_pixels::pack_rgba(output + i * 4, words[i]);
      } else {
        pack_recorded();
      }
      packed = true;
    }
    return packed_pixels();
  }

  Layer *source_layer() {
    if (nodes == max_nodes) return nullptr;
    auto &layer = layers[nodes++];
    layer.background = layer.foreground = 0;
    layer.color.reset();
    layer.transition.reset();
    layer.generator.reset();
    layer.convolution.reset();
    layer.glow.reset();
    layer.radius = 0;
    layer.materialized = true;
    return &layer;
  }

  std::span<uint32_t> output() {
    auto *layer = source_layer();
    return layer ? layer->output(size) : std::span<uint32_t>{};
  }

  bool compose(uint32_t background, uint32_t foreground, double opacity,
               freej_ops::LinearBlend blend = freej_ops::LinearBlend::none, Clip clip = {}) {
    if (nodes == max_nodes) return false;
    auto &layer = layers[nodes++];
    layer.background = background;
    layer.foreground = foreground;
    layer.opacity = opacity;
    layer.blend = blend;
    layer.clip = clip;
    layer.color.reset();
    layer.transition.reset();
    layer.generator.reset();
    layer.convolution.reset();
    layer.glow.reset();
    layer.radius = 0;
    layer.materialized = false;
    if (!recording) materialize(nodes);
    return true;
  }

  bool grade(uint32_t source, const std::array<int, 8> &uniform) {
    if (nodes == max_nodes) return false;
    auto &layer = layers[nodes++];
    layer.background = 0;
    layer.foreground = source;
    layer.color = uniform;
    layer.transition.reset();
    layer.generator.reset();
    layer.convolution.reset();
    layer.glow.reset();
    layer.radius = 0;
    layer.materialized = false;
    if (!recording) materialize(nodes);
    return true;
  }

  bool transition(freej_ops::Operation operation, unsigned progress,
                  uint32_t first, uint32_t second, uint32_t matte) {
    if (nodes == max_nodes) return false;
    auto &layer = layers[nodes++];
    layer.background = first;
    layer.foreground = second;
    layer.color.reset();
    layer.transition = Transition{operation, progress, matte};
    layer.generator.reset();
    layer.convolution.reset();
    layer.glow.reset();
    layer.radius = 0;
    layer.materialized = false;
    if (!recording) materialize(nodes);
    return true;
  }

  bool generate(freej_ops::Generator generator) {
    if (nodes == max_nodes) return false;
    auto &layer = layers[nodes++];
    layer.color.reset();
    layer.transition.reset();
    layer.generator = generator;
    layer.convolution.reset();
    layer.glow.reset();
    layer.radius = 0;
    layer.materialized = false;
    return true;
  }

  bool spatial(uint32_t source, unsigned radius, std::optional<freej_ops::Convolution> convolution = {},
               std::optional<freej_ops::Glow> glow = {}, freej_ops::Operation filter = {}) {
    if (nodes == max_nodes) return false;
    auto &layer = layers[nodes++];
    layer.background = 0;
    layer.foreground = source;
    layer.color.reset();
    layer.transition.reset();
    layer.generator.reset();
    layer.convolution = convolution;
    layer.glow = glow;
    layer.exactFilter = filter;
    layer.radius = radius;
    layer.materialized = false;
    // Reserve all storage needed to materialize this neighborhood and its
    // inputs on the same evaluation if the GPU cannot publish the result.
    if (!hd() && (radius || glow)) spatial_scratch.resize(size);
    layer.reserve(size);
    if (!recording) {
      materialize(nodes);
    } else {
      uint32_t reachable = 1u << (source - 1);
      for (uint32_t id = source; id > 0; --id) {
        if (!(reachable & (1u << (id - 1)))) continue;
        auto &input = layers[id - 1];
        if (!input.svg) input.reserve(size);
        reachable |= input.dependencies();
      }
    }
    return true;
  }

  const uint32_t *graph() {
    descriptor[0] = graph_version;
    descriptor[1] = nodes;
    descriptor[2] = width;
    descriptor[3] = height;
    descriptor[4] = rendered;
    for (uint32_t i = 0; i < nodes; ++i) {
      const auto &layer = layers[i];
      auto *record = descriptor.data() + graph_header_words + i * graph_node_words;
      std::fill_n(record, graph_node_words, 0u);
      if (!layer.materialized && layer.svgPlacement) {
        const auto &p = *layer.svgPlacement;
        record[0] = graph_svg_place;
        record[1] = layer.foreground;
        record[2] = uint32_t(p.x);
        record[3] = uint32_t(p.y);
        record[4] = p.width;
        record[5] = p.height;
        record[6] = p.opacity | (p.flags() << 8);
        record[7] = p.crop.left | (p.crop.top << 16);
        record[8] = p.crop.right | (p.crop.bottom << 16);
      } else if (layer.generator) {
        record[0] = layer.generator->operation == freej_ops::Operation::solid ? graph_solid : graph_checker;
        record[1] = layer.generator->value;
        record[2] = layer.generator->phase;
      } else if (!layer.materialized && layer.color) {
        record[0] = graph_color;
        record[1] = layer.foreground;
        std::copy_n(layer.color->begin(), 7, record + 2);
      } else if (!layer.materialized && layer.transition) {
        const auto [operation, progress, matte] = *layer.transition;
        record[0] = graph_transition;
        record[1] = layer.background;
        record[2] = layer.foreground;
        record[3] = matte;
        record[4] = unsigned(operation) - unsigned(freej_ops::Operation::crossfade);
        record[5] = progress;
      } else if (!layer.materialized && layer.radius) {
        record[0] = graph_gaussian;
        record[1] = layer.foreground;
        record[2] = layer.radius;
        const auto &weights = freej_ops::gaussian_weights[layer.radius];
        for (unsigned d = 0; d < weights.size(); ++d)
          record[3 + d / 2] |= uint32_t(weights[d]) << (16 * (d % 2));
      } else if (!layer.materialized && layer.convolution) {
        record[0] = graph_convolution;
        record[1] = layer.foreground;
        record[2] = uint32_t(layer.convolution->bias);
        const auto &weights = layer.convolution->weights;
        for (unsigned i = 0; i < weights.size(); ++i)
          record[3 + i / 2] |= uint32_t(uint16_t(weights[i])) << (16 * (i % 2));
      } else if (!layer.materialized && layer.glow) {
        const auto &glow = *layer.glow;
        record[0] = graph_glow;
        record[1] = layer.foreground;
        record[2] = glow.radius | (glow.threshold << 8) | (glow.spread << 16) | (glow.gain << 24);
        record[3] = glow.color;
        const auto &weights = freej_ops::gaussian_weights[glow.radius];
        for (unsigned i = 0; i < weights.size(); ++i)
          record[4 + i / 2] |= uint32_t(weights[i]) << (16 * (i % 2));
      } else if (!layer.materialized && layer.exactFilter != freej_ops::Operation{}) {
        record[0] = graph_exact_filter;
        record[1] = layer.foreground;
        record[2] = layer.exactFilter == freej_ops::Operation::sobel;
      } else if (!layer.materialized) {
        record[1] = layer.background;
        record[2] = layer.foreground;
        if (layer.blend == freej_ops::LinearBlend::none) {
          const auto opacity = std::bit_cast<uint64_t>(layer.opacity);
          record[0] = 1;
          record[3] = uint32_t(opacity);
          record[4] = uint32_t(opacity >> 32);
        } else {
          record[0] = uint32_t(layer.blend);
          record[3] = uint32_t(layer.opacity);
          record[5] = layer.clip.left;
          record[6] = layer.clip.top;
          record[7] = layer.clip.right;
          record[8] = layer.clip.bottom;
        }
      } else {
        // A CPU output owns its revision until the next evaluation. A pure
        // node materialized for a filter is also available as a CPU source.
        record[1] = uint32_t(reinterpret_cast<uintptr_t>(layer.words().data()));
        record[2] = size * sizeof(uint32_t);
        if (layer.svg) {
          record[3] = uint32_t(layer.svg->asset);
          record[4] = uint32_t(layer.svg->asset >> 32);
          record[5] = uint32_t(layer.svg->revision);
          record[6] = uint32_t(layer.svg->revision >> 32);
        }
      }
    }
    return descriptor.data();
  }

  Effect *effect(const f0r_plugin_descriptor_t *plugin) {
    if (effects == instances.size()) return nullptr;
    auto &slot = instances[effects++];
    if (slot.plugin == plugin) return &slot;
    slot.reset();
    if (std::find(initialized.begin(), initialized.end(), plugin) == initialized.end()) {
      if (!plugin->init()) return nullptr;
      initialized.push_back(plugin);
    }
    slot.instance = plugin->construct(width, height);
    if (!slot.instance) return nullptr;
    slot.plugin = plugin;
    return &slot;
  }
};

std::unique_ptr<Scene> scene;
const char *startup_error = "";

bool install_render(JSContext *cx, unsigned argc, JS::Value *vp) {
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (argc != 1 || !args[0].isObject() || !JS::IsCallable(&args[0].toObject()) ||
      !scene->render.isUndefined())
    return scene->fail("could not install the frame callback");
  scene->render = args[0];
  args.rval().setUndefined();
  return true;
}

bool svg_create(JSContext *cx, unsigned argc, JS::Value *vp) {
  if (scene->hd()) return scene->fail("HD scenes do not support SVG assets");
  return scene->svg.create(cx, argc, vp);
}

bool svg_access(JSContext *cx, unsigned argc, JS::Value *vp) {
  return scene->svg.access(cx, argc, vp);
}

bool svg_node(JSContext *cx, unsigned argc, JS::Value *vp) {
  if (scene->hd()) return scene->fail("HD scenes do not support SVG layers");
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (!scene->active || (argc != 1 && argc != 2)) return scene->fail("SVG rendering needs a frame and an asset");
  freej_svg::Placement place{0, 0, int(scene->width), int(scene->height)};
  const bool placed = argc == 2 && !args[1].isUndefined();
  if (placed && !freej_svg::read_placement(cx, args[1], place))
    return scene->fail("invalid SVG raster placement");
  if (placed && scene->nodes >= max_nodes - 1)
    return scene->fail("too many layers and effects in a frame");
  auto *out = scene->source_layer();
  if (!out) return scene->fail("too many layers and effects in a frame");
  out->svg = scene->svg.render(args[0]);
  if (!out->svg) return scene->fail("could not render SVG asset");
  // Keep the existing per-call admission limit. Exactly shared rasters use
  // the first source ID so the compositor's lifetime analysis sees one input.
  uint32_t source = scene->nodes;
  for (uint32_t id = 1; id < scene->nodes; ++id) {
    if (scene->layers[id - 1].svg == out->svg) {
      source = id;
      break;
    }
  }
  if (placed) {
    auto *node = scene->source_layer();
    node->foreground = source;
    node->svgPlacement = place;
    node->materialized = false;
    // Reserve fallback storage while recording, before dispatch can fail.
    node->reserve(scene->size);
    source = scene->nodes;
  }
  args.rval().setInt32(source);
  return true;
}

// The scene shell uses the exact operation table compiled into this reactor.
bool vector_api(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  JS::RootedObject names(cx, JS::NewArrayObject(cx, vector_ops().size()));
  if (!names) return false;
  unsigned index = 0;
  for (const auto &spec : vector_ops()) {
    JS::RootedString name(cx, JS_NewStringCopyN(cx, spec.name.data(), spec.name.size()));
    if (!name || !JS_SetElement(cx, names, index++, name)) return false;
  }
  if (!JS_DefineProperty(cx, names, "limit", freej_vector::operation_limit, JSPROP_READONLY)) return false;
  args.rval().setObject(*names);
  return true;
}

bool commands(JSContext *cx, JS::HandleValue input, VectorPainter &painter) {
  JS::RootedObject rows(cx), array(cx);
  uint32_t length;
  if (!list(cx, input, &rows, length) || length > freej_vector::operation_limit) return false;
  JS::RootedValue row(cx), value(cx);
  for (uint32_t i = 0; i < length; ++i) {
    uint32_t count;
    if (!freej_vector_js::element(cx, rows, i, &row) || !list(cx, row, &array, count) ||
        count < 1 || count > freej_vector::argument_limit + 1 ||
        !freej_vector_js::element(cx, array, 0, &value)) return false;
    const auto *spec = freej_vector::lookup(string(cx, value), count - 1);
    if (!spec) return false;
    VectorCommand command{spec->op};
    command.count = count - 1;
    for (uint32_t arg = 0; arg < command.count; ++arg)
      if (!freej_vector_js::element(cx, array, arg + 1, &value) ||
          !freej_vector_js::argument(cx, command, arg, value)) return false;
    if (!painter.apply(command)) return false;
  }
  return painter.complete();
}

bool vector_node(JSContext *cx, unsigned argc, JS::Value *vp) {
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (!scene->active || argc != 1) return scene->fail("VectorLayer is only available while drawing a frame");
  if (scene->hd()) return scene->fail("HD scenes do not support Cairo vector layers");
  auto out = scene->output();
  if (out.empty()) return scene->fail("too many layers and effects in a frame");
  std::fill(out.begin(), out.end(), 0);
  std::unique_ptr<cairo_surface_t, decltype(&cairo_surface_destroy)> surface(
      cairo_image_surface_create_for_data(reinterpret_cast<uint8_t *>(out.data()), CAIRO_FORMAT_ARGB32,
                                          scene->width, scene->height, scene->width * 4),
      cairo_surface_destroy);
  VectorPainter painter(surface.get());
  if (!commands(cx, args[0], painter)) return scene->fail("invalid VectorLayer drawing command");
  cairo_surface_flush(surface.get());
  vector_pixels_straight(out.data(), out.size());
  args.rval().setInt32(scene->nodes);
  return true;
}

bool parameters(JSContext *cx, Effect &effect, JS::HandleValue input, int parameter_count) {
  JS::RootedObject entries(cx);
  uint32_t count;
  if (!list(cx, input, &entries, count) || count > uint32_t(parameter_count)) return false;
  for (uint32_t i = 0; i < count; ++i) {
    JS::RootedValue row(cx), value(cx);
    JS::RootedObject pair(cx);
    uint32_t count;
    if (!JS_GetElement(cx, entries, i, &row) || !list(cx, row, &pair, count) || count != 2 ||
        !JS_GetElement(cx, pair, 0, &value))
      return false;
    const auto key = string(cx, value);
    if (key.size() < 2 || key.size() > 5 || key[0] != 'p' || key[1] == '0') return false;
    int index = 0;
    for (unsigned j = 1; j < key.size(); ++j) {
      if (key[j] < '0' || key[j] > '9') return false;
      index = index * 10 + (key[j] - '0');
    }
    if (index > parameter_count || !JS_GetElement(cx, pair, 1, &value)) return false;
    --index;
    f0r_param_info_t info{};
    effect.plugin->get_param_info(&info, index);
    switch (info.type) {
      case F0R_PARAM_BOOL:
      case F0R_PARAM_DOUBLE: {
        double value_number;
        if (info.type == F0R_PARAM_BOOL && value.isBoolean()) value_number = value.toBoolean();
        else if (!unit(value, value_number)) return false;
        effect.plugin->set_param_value(effect.instance, &value_number, index);
        break;
      }
      case F0R_PARAM_COLOR:
      case F0R_PARAM_POSITION: {
        JS::RootedObject parts(cx);
        uint32_t length;
        const bool color = info.type == F0R_PARAM_COLOR;
        if (!list(cx, value, &parts, length) || length != (color ? 3u : 2u)) return false;
        double components[3]{};
        for (unsigned j = 0; j < length; ++j)
          if (!JS_GetElement(cx, parts, j, &value) || !unit(value, components[j])) return false;
        if (color) {
          f0r_param_color_t col{float(components[0]), float(components[1]), float(components[2])};
          effect.plugin->set_param_value(effect.instance, &col, index);
        } else {
          f0r_param_position_t pos{components[0], components[1]};
          effect.plugin->set_param_value(effect.instance, &pos, index);
        }
        break;
      }
      case F0R_PARAM_STRING: {
        if (!value.isString()) return false;
        auto text = string(cx, value);
        if (text.size() > 4096) return false;
        f0r_param_string s = text.data();
        effect.plugin->set_param_value(effect.instance, &s, index);
        break;
      }
      default: return false;
    }
  }
  return true;
}

freej_engine::EffectAudit audit_wasi_effect(const f0r_plugin_descriptor_t *selected,
                                           const f0r_plugin_info_t &info) {
  if (!FREEJ_WASI_FREI0R_SOURCES_VERIFIED)
    return {freej_engine::AuditedFilter::none, "unverified-source"};
  return freej_engine::audit_effect(freej_engine::Frei0rBundle::wasi,
      FREEJ_WASI_FREI0R_SHA256, selected, info);
}

bool effect_node(JSContext *cx, unsigned argc, JS::Value *vp) {
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (!scene->active || (argc != 3 && argc != 4))
    return scene->fail("effect needs a plugin, input layers, and controls");
  if (scene->hd()) return scene->fail("HD scenes do not support frei0r plugins");
  const auto id = string(cx, args[0]);
  const auto *plugin = f0r_bundle_plugin_by_id(id.c_str());
  if (!plugin) return scene->fail("unknown frei0r effect");
  f0r_plugin_info_t info{};
  plugin->get_plugin_info(&info);
  const uint32_t arity = info.plugin_type == F0R_PLUGIN_TYPE_SOURCE ? 0 :
      info.plugin_type == F0R_PLUGIN_TYPE_FILTER ? 1 :
      info.plugin_type == F0R_PLUGIN_TYPE_MIXER2 ? 2 : 3;
  JS::RootedObject layer_ids(cx);
  uint32_t count;
  if (!list(cx, args[1], &layer_ids, count) || count != arity)
    return scene->fail("frei0r effect received the wrong number of input layers");
  const bool rgba = info.color_model == F0R_COLOR_MODEL_RGBA8888;
  const uint32_t *inputs[3]{};
  // Input and parameter getters can call another effect while an outer
  // plugin borrows filter_inputs. Keep nested calls eager so they stage
  // the same bytes in those shared buffers as the CPU renderer.
  const bool substitute = scene->substitute;
  const auto restore = mozilla::MakeScopeExit([substitute] { scene->substitute = substitute; });
  scene->substitute = false;
  const auto audited = substitute ? audit_wasi_effect(plugin, info).filter : freej_engine::AuditedFilter::none;
  uint32_t audited_input = 0;
  for (uint32_t i = 0; i < count; ++i) {
    JS::RootedValue handle(cx);
    if (!JS_GetElement(cx, layer_ids, i, &handle)) return false;
    if (argc == 4) {
      // The public scene shell checks opaque handles in its per-frame map.
      // A custom input array map cannot inject a numeric WASI layer ID.
      JS::RootedValue resolved(cx);
      if (!JS::Call(cx, JS::UndefinedHandleValue, args[3], JS::HandleValueArray(handle), &resolved))
        return scene->fail("unknown input layer");
      handle = resolved;
    }
    const auto id = scene->layer_id(handle);
    if (!id) return scene->fail("unknown input layer");
    if (audited != freej_engine::AuditedFilter::none) {
      audited_input = id;
      continue;
    }
    const auto &input = scene->materialize(id);
    if (rgba) {
      auto &temp = scene->filter_inputs[i];
      temp.resize(scene->size);
      std::transform(input.begin(), input.end(), temp.begin(), freej_pixels::swap_red_blue);
      inputs[i] = temp.data();
    } else if (scene->layers[id - 1].svg) {
      auto &temp = scene->filter_inputs[i];
      temp.assign(input.begin(), input.end());
      inputs[i] = temp.data();
    } else {
      inputs[i] = input.data();
    }
  }
  auto *effect = scene->effect(plugin);
  if (!effect || !parameters(cx, *effect, args[2], info.num_params))
    return scene->fail("frei0r effect could not start or rejected its controls");
  if (audited_input) {
    const auto filter = audited == freej_engine::AuditedFilter::invert0r ?
        freej_ops::Operation::invert : freej_ops::Operation::sobel;
    if (!scene->spatial(audited_input, 0, {}, {}, filter))
      return scene->fail("too many layers and effects in a frame");
    args.rval().setInt32(scene->nodes);
    return true;
  }
  auto out = scene->output();
  if (out.empty()) return scene->fail("too many layers and effects in a frame");
  if (arity <= 1 && plugin->update)
    plugin->update(effect->instance, scene->time, inputs[0], out.data());
  else if (plugin->update2)
    plugin->update2(effect->instance, scene->time, inputs[0], inputs[1], inputs[2], out.data());
  else
    return scene->fail("frei0r effect has no render function");
  ++scene->plugin_updates;
  if (rgba) std::transform(out.begin(), out.end(), out.begin(), freej_pixels::swap_red_blue);
  args.rval().setInt32(scene->nodes);
  return true;
}

bool over_node(JSContext *cx, unsigned argc, JS::Value *vp) {
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (!scene->active || argc == 0 ||
      !freej_ops::permits(freej_ops::version, freej_ops::Operation::straight_over, argc - 1))
    return scene->fail("over needs two input layers and opacity");
  const auto background = scene->layer_id(args[0]);
  const auto foreground = scene->layer_id(args[1]);
  double opacity;
  if (!background || !foreground || !unit(args[2], opacity))
    return scene->fail("invalid layer or opacity");
  if (!scene->compose(background, foreground, opacity))
    return scene->fail("too many layers and effects in a frame");
  args.rval().setInt32(scene->nodes);
  return true;
}

bool blend_clip(JSContext *cx, JS::HandleValue value, Clip &clip) {
  clip = {0, 0, scene->width, scene->height};
  if (value.isUndefined()) return true;
  JS::RootedObject array(cx);
  uint32_t count;
  if (!list(cx, value, &array, count) || count != 4) return false;
  std::array<int32_t, 4> box;
  for (uint32_t i = 0; i < box.size(); ++i) {
    JS::RootedValue coordinate(cx);
    if (!JS_GetElement(cx, array, i, &coordinate) || !integer(coordinate, box[i])) return false;
  }
  const auto [x, y, w, h] = box;
  if (w < 0 || h < 0) return false;
  const auto clamp = [](int64_t value, uint32_t extent) {
    return uint32_t(std::clamp<int64_t>(value, 0, extent));
  };
  clip = {clamp(x, scene->width), clamp(y, scene->height),
          clamp(int64_t(x) + w, scene->width), clamp(int64_t(y) + h, scene->height)};
  return true;
}

bool blend_node(JSContext *cx, unsigned argc, JS::Value *vp) {
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (!scene->active || argc != 5)
    return scene->fail("blend needs a mode, source and destination layers, opacity, and optional clip");
  std::array<char, 32> buffer;
  const auto name = operation_name(cx, args[0], buffer);
  const auto mode = freej_ops::linear_blend_mode(name);
  if (mode == freej_ops::LinearBlend::none)
    return scene->fail("unsupported layer blend mode");
  const auto source = scene->layer_id(args[1]);
  const auto destination = scene->layer_id(args[2]);
  if (!source || !destination) return scene->fail("invalid blend layer");
  int32_t opacity;
  if (!integer(args[3], opacity) || opacity < 0 || opacity > 255)
    return scene->fail("blend opacity must be an integer byte");
  Clip clip;
  if (!blend_clip(cx, args[4], clip)) return scene->fail("invalid blend clip");
  if (!scene->compose(destination, source, opacity, mode, clip))
    return scene->fail("too many layers and effects in a frame");
  args.rval().setInt32(scene->nodes);
  return true;
}

bool color_parameters(JSContext *cx, freej_ops::Operation operation, JS::HandleValue input,
                      std::array<int, 8> &uniform) {
  using freej_ops::Operation;
  const bool chroma_key = operation == Operation::chroma_key;
  double amount = operation == Operation::contrast || operation == Operation::saturation ? 1 : 0;
  double threshold = 0, softness = 0;
  std::array<double, 3> key{0, 1, 0};
  JS::RootedObject entries(cx);
  uint32_t size;
  if (!list(cx, input, &entries, size) || size > (chroma_key ? 3u : 1u)) return false;
  for (uint32_t i = 0; i < size; ++i) {
    JS::RootedObject pair(cx);
    JS::RootedValue row(cx), label(cx), value(cx);
    uint32_t count;
    if (!JS_GetElement(cx, entries, i, &row) || !list(cx, row, &pair, count) || count != 2 ||
        !JS_GetElement(cx, pair, 0, &label) || !label.isString() ||
        !JS_GetElement(cx, pair, 1, &value))
      return false;
    std::array<char, 32> buffer;
    const auto name = operation_name(cx, label, buffer);
    if (chroma_key && name == "key") {
      JS::RootedObject channels(cx);
      if (!list(cx, value, &channels, count) || count != key.size()) return false;
      for (uint32_t c = 0; c < key.size(); ++c)
        if (!JS_GetElement(cx, channels, c, &value) || !unit(value, key[c])) return false;
    } else {
      if (!value.isNumber()) return false;
      if (!chroma_key && name == "amount") amount = value.toNumber();
      else if (chroma_key && name == "threshold") threshold = value.toNumber();
      else if (chroma_key && name == "softness") softness = value.toNumber();
      else return false;
    }
  }
  return freej_ops::color_controls(operation, amount, key, threshold, softness, uniform);
}

bool color_node(JSContext *cx, unsigned argc, JS::Value *vp) {
  using freej_ops::Operation;
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (!scene->active || argc != 3)
    return scene->fail("color needs a native operation, input layer and controls");
  std::array<char, 32> buffer;
  const auto name = operation_name(cx, args[0], buffer);
  const auto operation = freej_ops::native_operation(name);
  if (operation < Operation::brightness || operation > Operation::chroma_key)
    return scene->fail("unsupported native color operation");
  const auto source = scene->layer_id(args[1]);
  if (!source) return scene->fail("invalid color layer");
  std::array<int, 8> uniform;
  if (!color_parameters(cx, operation, args[2], uniform))
    return scene->fail("invalid native color controls");
  if (!scene->grade(source, uniform))
    return scene->fail("too many layers and effects in a frame");
  args.rval().setInt32(scene->nodes);
  return true;
}

bool transition_node(JSContext *cx, unsigned argc, JS::Value *vp) {
  using freej_ops::Operation;
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (!scene->active || argc != 6)
    return scene->fail("transition needs a native operation, input layers and controls");
  std::array<char, 32> buffer;
  const auto name = operation_name(cx, args[0], buffer);
  const auto operation = freej_ops::native_operation(name);
  if (operation < Operation::crossfade || operation > Operation::luma_matte)
    return scene->fail("unsupported native transition operation");
  const bool has_matte = !args[3].isUndefined();
  if (!freej_ops::permits(freej_ops::version, operation, 2 + has_matte))
    return scene->fail("native transition received the wrong number of input layers");
  // Every valid frame layer has the same packed extent, including SVGs and
  // plugin results. Check all bindings, even when a clamped endpoint is used.
  const auto first = scene->layer_id(args[1]), second = scene->layer_id(args[2]);
  const auto matte = has_matte ? scene->layer_id(args[3]) : 0;
  if (!first || !second || (has_matte && !matte))
    return scene->fail("invalid native transition layer");
  std::int64_t clock, start, duration;
  unsigned progress;
  if (!args[4].isNumber() || !args[5].isNumber() ||
      !freej_ops::transition_nanoseconds(scene->time, clock) ||
      !freej_ops::transition_nanoseconds(args[4].toNumber(), start) ||
      !freej_ops::transition_nanoseconds(args[5].toNumber(), duration) ||
      !freej_ops::transition_progress(clock, start, duration, progress))
    return scene->fail("invalid native transition clock");
  if (!scene->transition(operation, progress, first, second, matte))
    return scene->fail("too many layers and effects in a frame");
  args.rval().setInt32(scene->nodes);
  return true;
}

bool generator_node(JSContext *cx, unsigned argc, JS::Value *vp) {
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (!scene->active || argc != 2 || !args[0].isBoolean() || !args[1].isNumber())
    return scene->fail("native source needs an unsigned 32-bit value");
  const auto number = args[1].toNumber();
  if (!freej_ops::in_range(number, 0, UINT32_MAX) || std::trunc(number) != number)
    return scene->fail("native source needs an unsigned 32-bit value");
  const auto operation = args[0].toBoolean() ? freej_ops::Operation::solid : freej_ops::Operation::checker;
  freej_ops::Generator generator{operation, uint32_t(number)};
  if (operation == freej_ops::Operation::checker) {
    std::int64_t tick;
    if (!freej_ops::spatial_nanoseconds(scene->time, tick) || !freej_ops::spatial_phase(tick, generator.phase))
      return scene->fail("invalid native source clock");
  }
  if (!scene->generate(generator))
    return scene->fail("too many layers and effects in a frame");
  args.rval().setInt32(scene->nodes);
  return true;
}

bool gaussian_node(JSContext *cx, unsigned argc, JS::Value *vp) {
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (!scene->active || argc != 2) return scene->fail("Gaussian blur needs an input layer and radius");
  const auto source = scene->layer_id(args[0]);
  if (!source) return scene->fail("invalid Gaussian layer");
  int32_t radius;
  if (!integer(args[1], radius) || radius < 0 || unsigned(radius) >= freej_ops::gaussian_weights.size())
    return scene->fail("Gaussian radius must be an integer from 0 to 8");
  if (radius && !scene->spatial(source, unsigned(radius)))
    return scene->fail("too many layers and effects in a frame");
  args.rval().setInt32(radius ? scene->nodes : source);
  return true;
}

bool convolution_node(JSContext *cx, unsigned argc, JS::Value *vp) {
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (!scene->active || argc != 4) return scene->fail("convolution needs an input and Q8 controls");
  const auto source = scene->layer_id(args[0]);
  if (!source) return scene->fail("invalid convolution layer");
  freej_ops::Convolution kernel;
  if (args[1].isString()) {
    std::array<char, 32> buffer;
    if (!freej_ops::convolution_preset(operation_name(cx, args[1], buffer), kernel))
      return scene->fail("invalid convolution preset");
  } else {
    if (!args[2].isUndefined()) {
      JS::RootedObject weights(cx);
      uint32_t count;
      if (!list(cx, args[2], &weights, count) || count != kernel.weights.size())
        return scene->fail("convolution weights require nine Q8 integers");
      JS::RootedValue weight(cx);
      for (unsigned i = 0; i < count; ++i) {
        int32_t value;
        if (!JS_GetElement(cx, weights, i, &weight) || !integer(weight, value) || value < INT16_MIN || value > INT16_MAX)
          return scene->fail("convolution weight exceeds signed 16-bit range");
        kernel.weights[i] = value;
      }
    }
    if (!integer(args[3], kernel.bias))
      return scene->fail("convolution bias requires a signed 32-bit Q8 integer");
  }
  if (!freej_ops::valid_convolution(kernel))
    return scene->fail("convolution accumulator exceeds signed 32-bit bounds");
  if (!scene->spatial(source, 0, kernel)) return scene->fail("too many layers and effects in a frame");
  args.rval().setInt32(scene->nodes);
  return true;
}

bool exact_filter_node(JSContext *cx, unsigned argc, JS::Value *vp) {
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (!scene->active || argc != 2 || !args[1].isBoolean())
    return scene->fail("native filter needs an input layer");
  const auto source = scene->layer_id(args[0]);
  if (!source) return scene->fail("invalid native filter layer");
  const auto filter = args[1].toBoolean() ? freej_ops::Operation::sobel : freej_ops::Operation::invert;
  if (!scene->spatial(source, 0, {}, {}, filter))
    return scene->fail("too many layers and effects in a frame");
  args.rval().setInt32(scene->nodes);
  return true;
}

bool glow_node(JSContext *cx, unsigned argc, JS::Value *vp) {
  const auto args = JS::CallArgsFromVp(argc, vp);
  if (!scene->active || argc != 6) return scene->fail("native glow needs an input and controls");
  const auto source = scene->layer_id(args[0]);
  if (!source) return scene->fail("invalid native glow layer");
  freej_ops::Glow glow;
  unsigned *fields[] = {&glow.radius, &glow.threshold, &glow.spread, &glow.gain, &glow.color};
  for (unsigned i = 0; i < std::size(fields); ++i) {
    if (args[i + 1].isUndefined()) continue;
    int32_t value;
    if (!integer(args[i + 1], value) || value < 0)
      return scene->fail("invalid native glow controls");
    *fields[i] = unsigned(value);
  }
  if (!freej_ops::valid_glow(glow)) return scene->fail("native glow controls are out of range");
  if (glow.gain && !scene->spatial(source, 0, {}, glow))
    return scene->fail("too many layers and effects in a frame");
  args.rval().setInt32(glow.gain ? scene->nodes : source);
  return true;
}

void json_string(std::string &out, const char *text) {
  out += '"';
  for (const auto *p = reinterpret_cast<const unsigned char *>(text ? text : ""); *p; ++p) {
    if (*p == '"' || *p == '\\') out += '\\';
    if (*p < 32) {
      constexpr char hex[] = "0123456789abcdef";
      out += "\\u00";
      out += hex[*p >> 4];
      out += hex[*p & 15];
    } else {
      out += char(*p);
    }
  }
  out += '"';
}

} // namespace

extern "C" void *__real_sbrk(intptr_t increment);

// The pinned WASI libc obtains all new linear pages through sbrk. Deny
// growth before memory.grow so the allocator can return ENOMEM to its caller.
extern "C" void *__wrap_sbrk(intptr_t increment) {
  if (!hd_memory_limit || increment <= 0 ||
      uint64_t(__builtin_wasm_memory_size(0)) * wasm_page_bytes + uint64_t(increment) <= hd_memory_limit)
    return __real_sbrk(increment);
  hd_growth_denied = true;
  errno = ENOMEM;
  return reinterpret_cast<void *>(intptr_t(-1));
}

static int init_scene(uint32_t width, uint32_t height, HdBuffers storage) {
  startup_error = "could not initialize SpiderMonkey";
  static const bool js_initialized = JS_Init();
  if (!js_initialized) return 0;
  auto *cx = JS_NewContext(32 * 1024 * 1024);
  if (!cx) return 0;
  scene.reset(new (std::nothrow) Scene(cx, width, height, std::move(storage)));
  if (!scene) {
    JS_DestroyContext(cx);
    return 0;
  }
  scene->error = startup_error;
  JS::RealmOptions options;
  if (!JS::InitSelfHostedCode(cx)) return 0;
  scene->global = JS_NewGlobalObject(cx, &global_class, nullptr, JS::FireOnNewGlobalHook, options);
  if (!scene->global) return 0;
  JSAutoRealm realm(cx, scene->global);
  return JS::InitRealmStandardClasses(cx) &&
         JS_DefineFunction(cx, scene->global, "__freejInstallRender", install_render, 1, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejVectorApi", vector_api, 0, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejVector", vector_node, 1, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejEffect", effect_node, 4, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejOver", over_node, 3, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejBlend", blend_node, 5, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejColor", color_node, 3, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejTransition", transition_node, 6, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejGenerate", generator_node, 2, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejBlur", gaussian_node, 2, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejConvolve", convolution_node, 4, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejExactFilter", exact_filter_node, 2, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejGlow", glow_node, 6, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejSvgCreate", svg_create, 1, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejSvgAccess", svg_access, 3, 0) &&
         JS_DefineFunction(cx, scene->global, "__freejSvgNode", svg_node, 1, 0);
}

extern "C" int freej_init(uint32_t width, uint32_t height) {
  if (scene || !freej_ops::packed_extent(width, height) ||
      width < 8 || height < 8 || width > 1024 || height > 1024 ||
      width % 8 || height % 8) {
    startup_error = "canvas dimensions must be multiples of 8 between 8 and 1024";
    return 0;
  }
  return init_scene(width, height, {});
}

static int reserve_hd_scene(uint32_t width, uint32_t height, size_t bytes) {
  startup_error = "could not reserve HD WASM memory";
  HdBuffers storage;
  if (!storage.reserve(size_t(width) * height * 4)) return 0;
  // Linear memory never shrinks. Re-probe the engine allowance only if
  // this arena is larger than one already admitted in this instance. Every
  // scene still reserves its own full recovery arena under the current cap.
  if (bytes <= hd_probed_arena_bytes)
    return init_scene(width, height, std::move(storage));

  // Exercise linear-memory capacity before any scene or plugin side effects.
  // Use several allocations so reloads can reuse pages surrounding live
  // SpiderMonkey data left by its process-wide initialization.
  {
    constexpr size_t block_bytes = 1024 * 1024;
    std::array<std::unique_ptr<uint8_t, FreeAllocation>, hd_engine_reserve / block_bytes> headroom;
    for (auto &block : headroom) {
      block.reset(static_cast<uint8_t *>(std::malloc(block_bytes)));
      if (!block) return 0;
      // Keep the capacity probe observable even in an optimized WASI build.
      static_cast<volatile uint8_t *>(block.get())[block_bytes - 1] = 0;
    }
  }
  hd_probed_arena_bytes = bytes;
  return init_scene(width, height, std::move(storage));
}

extern "C" int freej_init_hd(uint32_t width, uint32_t height, uint32_t arena_budget, uint32_t linear_budget) {
  if (scene) return 0;
  if (!((width == 1280 && height == 720) || (width == 1920 && height == 1080)) ||
      !freej_ops::packed_extent(width, height)) {
    startup_error = "HD canvas sizes are 1280x720 and 1920x1080";
    return 0;
  }
  // All layer slots, one spatial scratch surface, one packed recovery
  // surface and the source mailbox. No HD pixel allocation can grow memory
  // after frame graph views are exposed to the host.
  const uint64_t bytes = uint64_t(width) * height * 4 * HdBuffers::surface_count + max_source_bytes;
  startup_error = "could not reserve HD WASM memory";
  if (bytes > arena_budget || bytes + hd_engine_reserve > linear_budget) return 0;
  linear_budget -= linear_budget % wasm_page_bytes;
  if (uint64_t(__builtin_wasm_memory_size(0)) * wasm_page_bytes > linear_budget) {
    startup_error = hd_budget_error;
    return 0;
  }
  hd_memory_limit = linear_budget;
  hd_growth_denied = false;
  if (reserve_hd_scene(width, height, size_t(bytes))) return 1;
  scene.reset();
  hd_memory_limit = 0;
  if (hd_growth_denied) startup_error = hd_budget_error;
  hd_growth_denied = false;
  return 0;
}

extern "C" void freej_close() {
  scene.reset();
  hd_memory_limit = 0;
  hd_growth_denied = false;
}

extern "C" char *freej_source(uint32_t size) {
  if (!scene || !size || size > max_source_bytes) return nullptr;
  if (!scene->hd()) scene->source.resize(size);
  scene->source_length = size;
  return scene->source_data();
}

extern "C" int freej_load() {
  if (!scene || !scene->global) return 0;
  hd_growth_denied = false;
  auto *cx = scene->cx;
  JSAutoRealm realm(cx, scene->global);
  JS::CompileOptions options(cx);
  options.setFileAndLine("freej-scene.js", 1);
  JS::SourceText<mozilla::Utf8Unit> source;
  JS::RootedValue result(cx);
  scene->error = "could not load scene";
  if (!source.init(cx, scene->source_data(), scene->source_length, JS::SourceOwnership::Borrowed) ||
      !JS::Evaluate(cx, options, source, &result) || hd_growth_denied) {
    scene->read_error();
    return 0;
  }
  scene->clear_source();
  return 1;
}

static bool evaluate_frame(double time, bool with_input, bool recording, bool substitute = false) {
  if (!scene || !scene->global) return false;
  hd_growth_denied = false;
  scene->rendered = 0;
  scene->packed = false;
  scene->plugin_updates = 0;
  scene->svg.begin_frame();
  for (auto &layer : scene->layers) {
    layer.svg.reset();
    layer.svgPlacement.reset();
    layer.exactFilter = {};
  }
  auto *cx = scene->cx;
  JSAutoRealm realm(cx, scene->global);
  JS::RootedValue render(cx), result(cx);
  JS::RootedValueArray<4> args(cx);
  args[0].setDouble(time);
  args[1].setInt32(scene->width);
  args[2].setInt32(scene->height);
  args[3].setUndefined();
  if (with_input) {
    auto *input = JS_NewStringCopyUTF8N(cx, JS::UTF8Chars(scene->source_data(), scene->source_length));
    scene->clear_source();
    if (!input) {
      scene->error = "could not read frame input";
      scene->read_error();
      return false;
    }
    args[3].setString(input);
  }
  scene->error = "scene must return a layer";
  scene->nodes = scene->effects = 0;
  scene->time = time;
  scene->recording = recording;
  scene->substitute = substitute;
  scene->active = true;
  scene->failed = false;
  render = scene->render.get();
  const bool ok = (!render.isUndefined() || JS_GetProperty(cx, scene->global, "__freejRender", &render)) &&
                  JS::Call(cx, JS::UndefinedHandleValue, render, args, &result);
  scene->active = false;
  for (uint32_t i = scene->effects; i < scene->instances.size(); ++i)
    scene->instances[i].reset();
  if (!ok || scene->failed || hd_growth_denied) {
    scene->read_error();
    return false;
  }
  scene->rendered = scene->layer_id(result);
  return scene->rendered != 0;
}

extern "C" const uint8_t *freej_frame_pixels() {
  return scene ? scene->frame_pixels() : nullptr;
}

extern "C" const uint8_t *freej_frame(double time) {
  return evaluate_frame(time, false, false) ? freej_frame_pixels() : nullptr;
}

// The host writes UTF-8 input to the freej_source buffer before drawing.
extern "C" const uint8_t *freej_frame_input(double time) {
  return evaluate_frame(time, true, false) ? freej_frame_pixels() : nullptr;
}

extern "C" const uint32_t *freej_frame_graph(double time, int with_input, int substitute) {
  return evaluate_frame(time, with_input != 0, true, substitute != 0) ? scene->graph() : nullptr;
}

extern "C" uint32_t freej_plugin_updates() {
  return scene ? scene->plugin_updates : 0;
}

extern "C" uint32_t freej_svg_rasters() {
  return scene ? scene->svg.rasters : 0;
}

extern "C" uint32_t freej_svg_unpacks() {
  return scene ? scene->svg.unpacks : 0;
}

extern "C" const char *freej_error() {
  if (hd_growth_denied) return hd_budget_error;
  return scene ? scene->error.c_str() : startup_error;
}

extern "C" const char *freej_effect_audit() {
  static const std::string result = [] {
    std::string out = "[";
    for (const auto &provider : freej_engine::audited_providers) {
      if (out.size() > 1) out += ',';
      const auto *selected = f0r_bundle_plugin_by_id(provider.id);
      f0r_plugin_info_t info{};
      if (selected) selected->get_plugin_info(&info);
      const auto audit = audit_wasi_effect(selected, info);
      out += "{\"id\":";
      json_string(out, provider.id);
      out += ",\"status\":";
      json_string(out, audit.status);
      out += '}';
    }
    out += ']';
    return out;
  }();
  return result.c_str();
}

extern "C" const char *freej_inventory() {
  static const std::string result = [] {
    constexpr const char *types[] = {"filter", "generator", "mixer2", "mixer3"};
    constexpr const char *parameters[] = {"boolean", "number", "color", "position", "string"};
    std::string out = "[";
    for (size_t i = 0; i < f0r_bundle_plugin_count(); ++i) {
      if (i) out += ',';
      const auto *plugin = f0r_bundle_plugin_by_index(i);
      f0r_plugin_info_t info{};
      plugin->get_plugin_info(&info);
      out += "{\"id\":";
      json_string(out, plugin->id);
      out += ",\"name\":";
      json_string(out, info.name);
      out += ",\"kind\":";
      json_string(out, types[info.plugin_type]);
      out += ",\"description\":";
      json_string(out, info.explanation);
      out += ",\"parameters\":[";
      for (int j = 0; j < info.num_params; ++j) {
        if (j) out += ',';
        f0r_param_info_t parameter{};
        plugin->get_param_info(&parameter, j);
        out += "{\"id\":\"p" + std::to_string(j + 1) + "\",\"name\":";
        json_string(out, parameter.name);
        out += ",\"type\":";
        json_string(out, parameters[parameter.type]);
        out += ",\"description\":";
        json_string(out, parameter.explanation);
        out += '}';
      }
      out += "]}";
    }
    out += ']';
    return out;
  }();
  return result.c_str();
}
