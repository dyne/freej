#include "artwork.h"
#include "../engine/frame_diagnostics.h"
#include "../engine/vector_diagnostics.h"
#include "show_host.h"
#include "geo_path_js.h"
#include "rgba_pixels.h"
#include <js/experimental/TypedData.h>
#include <js/Promise.h>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <utility>

namespace freej_windows {
namespace {

const JSClass drawing_target = {"Drawing", JSCLASS_HAS_RESERVED_SLOTS(1)};
const JSClass geometry_class = {"GeometryLayer", JSCLASS_HAS_RESERVED_SLOTS(1), &freej_wrapper_ops};
const JSClass vector_class = {"VectorLayer", JSCLASS_HAS_RESERVED_SLOTS(1), &freej_wrapper_ops};
const JSClass text_class = {"TextLayer", JSCLASS_HAS_RESERVED_SLOTS(1), &freej_wrapper_ops};
const JSClass generator_class = {"GeneratorLayer", JSCLASS_HAS_RESERVED_SLOTS(1), &freej_wrapper_ops};

template<Artwork Kind, const JSClass *Class>
bool construct(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  return script_call(cx, [&] {
    constexpr unsigned count = Kind == Artwork::text ? 0 : Kind == Artwork::generator ? 3 : 2;
    if (argc != count) JS_ERROR("expected layer dimensions and a registration for GeneratorLayer");
    int32_t w = 1, h = 1;
    std::string registration;
    if constexpr (Kind != Artwork::text) {
      if (!js_get_int(cx, args[0], w) || !js_get_int(cx, args[1], h) ||
          w != args[0].toNumber() || h != args[1].toNumber())
        JS_ERROR("expected integer layer dimensions");
    }
    if constexpr (Kind == Artwork::generator)
      if (!js_get_string(cx, args[2], registration)) return false;
    JS::RootedObject object(cx, JS_NewObjectForConstructor(cx, Class, args));
    if (!object) return false;
    js_set_private(object, show_owner(cx).create(Kind, w, h, registration));
    root_object(cx, object);
    args.rval().setObject(*object);
    return true;
  });
}

struct DrawScope {
  Drawing &drawing;
  CairoSurface scratch{nullptr, cairo_surface_destroy};
  std::optional<VectorPainter> painter;
  std::size_t operations = 0;
  bool failed = false;

  bool prepare(bool clear_first) {
    if (++operations > 65536) return false;
    if (!painter) {
      scratch = drawing.prepare(clear_first);
      painter.emplace(scratch.get(), drawing.paint().context());
    }
    return painter->ok();
  }
};

struct Target {
  Drawing *layer = nullptr;
  DrawScope *scope = nullptr;

  bool read(JSContext *cx, JS::HandleValue value) {
    if (value.isObject() && JS::GetClass(&value.toObject()) == &drawing_target) {
      scope = JS::GetMaybePtrFromReservedSlot<DrawScope>(&value.toObject(), 0);
      if (!scope) JS_ERROR("drawing target is outside its callback");
      return true;
    }
    auto *native = layer_object(cx, value);
    if (!native) return false;
    layer = &show_owner(cx).drawing(native);
    if (layer->active) JS_ERROR("use the scoped drawing target inside draw()");
    return true;
  }

  template<typename Paint>
  bool apply(Paint paint, bool clear_first = false) {
    if (scope) {
      try {
        return scope->prepare(clear_first) && paint(*scope->painter);
      } catch (...) {
        // Preparation now happens inside JS. A caught allocation error must
        // still reject this transaction rather than publish a later operation.
        scope->failed = true;
        throw;
      }
    }
    layer->changed();
    return paint(layer->paint());
  }
};

bool read_value(JSContext *cx, JS::HandleValue value, VectorOp op, double &out) {
  if (!value.isString()) return js_get_double(cx, value, out);
  std::string name;
  if (!js_get_string(cx, value, name)) return false;
  const auto style = vector_style_value(op, name);
  if (!style) JS_ERROR("unknown vector style");
  out = *style;
  return true;
}

bool read_dash(JSContext *cx, JS::HandleValue value, std::vector<double> &out) {
  uint32_t count;
  if (!freej_path_js::array_length(cx, value, count)) return false;
  if (count > 32) JS_ERROR("dash pattern exceeds 32 entries");
  JS::RootedObject array(cx, &value.toObject());
  JS::RootedValue item(cx);
  out.resize(count);
  for (uint32_t i = 0; i < count; ++i) {
    if (!freej_path_js::dense_element(cx, array, i, &item) || !js_get_double(cx, item, out[i])) return false;
  }
  return true;
}

template<VectorOp Op, bool LegacyColor = false>
bool vector_operation(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  return script_call(cx, [&] {
    Target target;
    if (!target.read(cx, args.thisv())) return false;
    const auto apply = [&] {
      if constexpr (Op == VectorOp::stroke) {
        if (argc && args[0].isObject()) {
          freej_path_js::Stroke stroke;
          return argc <= 2 && freej_path_js::read_stroke(cx, argc, args, stroke) &&
            target.apply([&](auto &painter) {
              return painter.stroke_path(*stroke.path, stroke.end, stroke.offset, stroke.ink);
            });
        }
      }
      VectorCommand command{Op};
      if (argc > command.args.size()) return false;
      command.count = argc;
      for (unsigned i = 0; i < argc; ++i) {
        if constexpr (Op == VectorOp::line_dash) {
          if (i == 0) {
            if (!read_dash(cx, args[i], command.dashes)) return false;
            continue;
          }
        }
        if (!read_value(cx, args[i], Op, command.args[i])) return false;
      }
      if constexpr (LegacyColor) {
        if (argc == 1 || argc == 2) {
          const auto grey = command.args[0];
          command.args = {grey, grey, grey, argc == 1 ? 255.0 : command.args[1]};
          command.count = 4;
        }
      }
      // Vector clear resets clipping and uses SOURCE/CLEAR for the whole target,
      // even with translucent ink. All other first operations retain the copy.
      return target.apply([&](auto &painter) {
        return freej_engine::observation::apply_vector_command(painter, command);
      }, Op == VectorOp::clear);
    };
    if (!apply()) {
      if (target.scope) target.scope->failed = true;
      if (JS_IsExceptionPending(cx)) return false;
      JS_ReportErrorUTF8(cx, "invalid drawing operation: %s", vector_spec(Op).name.data());
      return false;
    }
    args.rval().setUndefined();
    return true;
  });
}

bool geometry_clear(JSContext *cx, unsigned argc, JS::Value *vp) {
  if (argc) return vector_operation<VectorOp::clear>(cx, argc, vp);
  auto args = JS::CallArgsFromVp(argc, vp);
  return script_call(cx, [&] {
    Target target;
    if (!target.read(cx, args.thisv())) return false;
    if (!target.apply([](VectorPainter &painter) {
      auto *cr = painter.context();
      cairo_save(cr);
      cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
      cairo_paint(cr);
      cairo_restore(cr);
      return painter.ok();
    })) {
      if (target.scope) target.scope->failed = true;
      JS_ERROR("could not clear the geometry layer");
    }
    args.rval().setUndefined();
    return true;
  });
}

enum class Shape { line, hline, vline, box, fill_box, circle, pixel };
template<Shape Kind>
bool geometry_operation(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  return script_call(cx, [&] {
    Target target;
    if (!target.read(cx, args.thisv())) return false;
    constexpr unsigned count = Kind == Shape::pixel ? 2 :
      Kind == Shape::line || Kind == Shape::box || Kind == Shape::fill_box ? 4 : 3;
    std::array<double, 4> a{};
    if (argc < count || argc > count + 1) JS_ERROR("invalid geometry operation arguments");
    for (unsigned i = 0; i < count; ++i) {
      if (!js_get_double(cx, args[i], a[i]) || std::abs(a[i]) > 32767)
        JS_ERROR("geometry coordinates are outside the supported range");
    }
    std::optional<std::uint32_t> ink;
    if (argc == count + 1) {
      double color;
      if (!js_get_double(cx, args[count], color) || color < 0 || color > UINT32_MAX)
        JS_ERROR("expected packed RGBA ink");
      ink = static_cast<std::uint32_t>(color);
    }
    if constexpr (Kind == Shape::circle) {
      if (a[2] < 0) JS_ERROR("circle radius must be nonnegative");
    }
    if (!target.apply([&](VectorPainter &painter) {
      auto *cr = painter.context();
      cairo_save(cr);
      if (ink) freej_engine::observation::apply_vector_command(painter, {VectorOp::color, {double(*ink)}, 1});
      cairo_new_path(cr);
      cairo_set_line_width(cr, 1);
      if constexpr (Kind == Shape::box || Kind == Shape::fill_box || Kind == Shape::pixel) {
        const double x = Kind == Shape::pixel ? a[0] : std::min(a[0], a[2]);
        const double y = Kind == Shape::pixel ? a[1] : std::min(a[1], a[3]);
        if constexpr (Kind == Shape::box) {
          cairo_rectangle(cr, x + .5, y + .5, std::abs(a[2] - a[0]), std::abs(a[3] - a[1]));
          cairo_stroke(cr);
        } else {
          cairo_rectangle(cr, x, y, Kind == Shape::pixel ? 1 : std::abs(a[2] - a[0]) + 1,
                                    Kind == Shape::pixel ? 1 : std::abs(a[3] - a[1]) + 1);
          cairo_fill(cr);
        }
      } else {
        if constexpr (Kind == Shape::circle) {
          cairo_arc(cr, a[0] + .5, a[1] + .5, a[2], 0, 2 * std::numbers::pi);
        } else {
          if constexpr (Kind == Shape::hline) a = {a[0], a[2], a[1], a[2]};
          if constexpr (Kind == Shape::vline) a = {a[0], a[1], a[0], a[2]};
          cairo_set_line_cap(cr, CAIRO_LINE_CAP_SQUARE);
          cairo_move_to(cr, a[0] + .5, a[1] + .5);
          cairo_line_to(cr, a[2] + .5, a[3] + .5);
        }
        cairo_stroke(cr);
      }
      cairo_restore(cr);
      return painter.ok();
    })) {
      if (target.scope) target.scope->failed = true;
      JS_ERROR("unable to draw geometry");
    }
    args.rval().setUndefined();
    return true;
  });
}

template<std::size_t... N>
constexpr auto vector_methods(std::index_sequence<N...>) {
  return std::array<JSNative, sizeof...(N)>{vector_operation<static_cast<VectorOp>(N)>...};
}

bool add_drawing_methods(JSContext *cx, JS::HandleObject object) {
  static constexpr auto callbacks = vector_methods(
    std::make_index_sequence<static_cast<unsigned>(VectorOp::blur_mask) + 1>{});
  for (const auto &spec : vector_ops()) {
    if (!JS_DefineFunction(cx, object, spec.name.data(), callbacks[static_cast<unsigned>(spec.op)], spec.min_args, 0))
      return false;
  }
  static const JSFunctionSpec aliases[] = {
    JS_FN("set_color", (vector_operation<VectorOp::color, true>), 3, 0),
    JS_FN("path", js_method<freej_path_js::create>, 0, 0),
    JS_FN("pixel", geometry_operation<Shape::pixel>, 2, 0),
    JS_FN("line", geometry_operation<Shape::line>, 4, 0),
    JS_FN("aaline", geometry_operation<Shape::line>, 4, 0),
    JS_FN("hline", geometry_operation<Shape::hline>, 3, 0),
    JS_FN("vline", geometry_operation<Shape::vline>, 3, 0),
    JS_FN("rectangle", geometry_operation<Shape::box>, 4, 0),
    JS_FN("rectangle_fill", geometry_operation<Shape::fill_box>, 4, 0),
    JS_FN("circle", geometry_operation<Shape::circle>, 3, 0),
    JS_FN("aacircle", geometry_operation<Shape::circle>, 3, 0),
    JS_FS_END
  };
  static const JSPropertySpec styles[] = {
    JS_PSGS("fillStyle", nullptr, vector_operation<VectorOp::fill_rule>, 0),
    JS_PSGS("lineWidth", nullptr, vector_operation<VectorOp::line_width>, 0),
    JS_PSGS("lineCap", nullptr, vector_operation<VectorOp::line_cap>, 0),
    JS_PSGS("lineJoin", nullptr, vector_operation<VectorOp::line_join>, 0),
    JS_PSGS("miterLimit", nullptr, vector_operation<VectorOp::miter_limit>, 0),
    JS_PS_END
  };
  return JS_DefineFunctions(cx, object, aliases) && JS_DefineProperties(cx, object, styles);
}

bool draw(JSContext *cx, unsigned argc, JS::Value *vp) {
  freej_engine::observation::Phase callback(freej_engine::observation::Stage::native_callback);
  auto args = JS::CallArgsFromVp(argc, vp);
  return script_call(cx, [&] {
    if (argc != 1 || !args[0].isObject() || !JS::IsCallable(&args[0].toObject()))
      JS_ERROR("draw requires a synchronous callback");
    Target target;
    if (!target.read(cx, args.thisv()) || !target.layer) return false;
    auto &drawing = *target.layer;
    DrawScope scope{drawing};
    JS::RootedObject receiver(cx, JS_NewObject(cx, &drawing_target));
    if (!receiver || !add_drawing_methods(cx, receiver)) return false;
    if (JS::GetClass(&args.thisv().toObject()) == &geometry_class &&
        !JS_DefineFunction(cx, receiver, "clear", geometry_clear, 0, 0)) return false;
    JS::SetReservedSlot(receiver, 0, JS::PrivateValue(&scope));
    drawing.active = true;
    JS::RootedValue result(cx);
    JS::RootedValue receiver_value(cx, JS::ObjectValue(*receiver));
    const bool success = JS::Call(cx, JS::UndefinedHandleValue, args[0],
                                  JS::HandleValueArray(receiver_value), &result);
    drawing.active = false;
    JS::SetReservedSlot(receiver, 0, JS::UndefinedValue());
    if (!success) return false;
    JS::RootedObject returned(cx, result.isObject() ? &result.toObject() : nullptr);
    if (scope.failed || (scope.painter && !scope.painter->complete()) || (returned && JS::IsPromiseObject(returned)))
      JS_ERROR("drawing callback failed, returned a promise, or left drawing state unbalanced");
    drawing.publish(std::move(scope.scratch));
    args.rval().setBoolean(true);
    return true;
  });
}

bool rgba(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  return script_call(cx, [&] {
    Target target;
    if (!target.read(cx, args.thisv()) || !target.layer) return false;
    std::string format = "straight";
    if (argc && !js_get_string(cx, args[0], format)) return false;
    if (format != "straight" && format != "premultiplied") JS_ERROR("unknown RGBA format");
    auto frame = target.layer->frame();
    JS::RootedObject pixels(cx, JS_NewUint8Array(cx, std::size_t(frame.width) * frame.height * 4));
    JS::RootedObject result(cx, JS_NewPlainObject(cx));
    if (!pixels || !result) return false;
    {
      JS::AutoCheckCannotGC no_gc;
      bool shared;
      auto *out = JS_GetUint8ArrayData(pixels, &shared, no_gc);
      const auto *in = static_cast<const std::uint32_t *>(frame.pixels);
      const auto count = std::size_t(frame.width) * frame.height;
      for (std::size_t i = 0; i < count; ++i)
        freej_pixels::pack_rgba(out + i * 4, format == "straight" ? in[i] : freej_pixels::associate(in[i]));
    }
    JS::RootedString alpha(cx, JS_NewStringCopyN(cx, format.data(), format.size()));
    if (!alpha) return false;
    JS::RootedValue mode(cx, JS::StringValue(alpha)), data(cx, JS::ObjectValue(*pixels));
    if (!JS_DefineProperty(cx, result, "alpha", mode, JSPROP_ENUMERATE) ||
        !JS_DefineProperty(cx, result, "pixels", data, JSPROP_ENUMERATE) ||
        !JS_DefineProperty(cx, result, "width", frame.width, JSPROP_ENUMERATE) ||
        !JS_DefineProperty(cx, result, "height", frame.height, JSPROP_ENUMERATE) ||
        !JS_DefineProperty(cx, result, "stride", frame.width * 4, JSPROP_ENUMERATE)) return false;
    args.rval().setObject(*result);
    return true;
  });
}

enum class TextOp { font, size, color, print, measure };
template<TextOp Op>
bool text_operation(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  return script_call(cx, [&] {
    if (!args.thisv().isObject() || JS::GetClass(&args.thisv().toObject()) != &text_class)
      JS_ERROR("expected a TextLayer");
    auto *layer = layer_object(cx, args.thisv());
    if (!layer) return false;
    auto &drawing = show_owner(cx).drawing(layer);
    args.rval().setUndefined();
    if constexpr (Op == TextOp::size) {
      double size;
      if (argc != 1 || !js_get_double(cx, args[0], size) || size < 1 || size > 512)
        JS_ERROR("text size must be in [1, 512]");
      drawing.font_size = size;
    } else if constexpr (Op == TextOp::color) {
      if (argc != 3 && argc != 4) JS_ERROR("text color requires RGB and optional alpha");
      std::uint32_t rgba = 0xff;
      for (unsigned i = 0; i < argc; ++i) {
        int32_t component;
        if (!js_get_int(cx, args[i], component) || component < 0 || component > 255)
          JS_ERROR("text color channels must be in [0, 255]");
        const auto shift = 24 - i * 8;
        rgba = (rgba & ~(0xffu << shift)) | (std::uint32_t(component) << shift);
      }
      drawing.ink = rgba;
    } else {
      std::string text;
      if (argc != 1 || !js_get_string(cx, args[0], text) || text.size() > 16384 ||
          text.find('\0') != std::string::npos) JS_ERROR("expected a short text string");
      if constexpr (Op == TextOp::font) drawing.font = std::move(text);
      if constexpr (Op == TextOp::print) drawing.print(text);
      if constexpr (Op == TextOp::measure) {
        auto [w, h] = drawing.measure(text);
        JS::RootedValueArray<2> values(cx);
        values[0].setInt32(w);
        values[1].setInt32(h);
        auto *array = JS::NewArrayObject(cx, values);
        if (!array) return false;
        args.rval().setObject(*array);
      }
    }
    return true;
  });
}

bool generator_parameter(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  return script_call(cx, [&] {
    auto *layer = layer_object(cx, args.thisv());
    if (!layer) return false;
    args.rval().setUndefined();
    return freej_show::parameter(cx, *show_owner(cx).generator(layer), argc, args, true);
  });
}
}

bool register_artwork(JSContext *cx, JS::HandleObject global, JS::HandleObject base) {
  static const JSFunctionSpec drawing_methods[] = {
    JS_FN("draw", draw, 1, 0), JS_FN("rgba", rgba, 0, 0), JS_FS_END
  };
  static const JSFunctionSpec geometry_methods[] = {
    JS_FN("clear", geometry_clear, 0, 0), JS_FS_END
  };
  static const JSFunctionSpec text_methods[] = {
    JS_FN("font", text_operation<TextOp::font>, 1, 0), JS_FN("size", text_operation<TextOp::size>, 1, 0),
    JS_FN("color", text_operation<TextOp::color>, 3, 0), JS_FN("print", text_operation<TextOp::print>, 1, 0),
    JS_FN("calculate_size", text_operation<TextOp::measure>, 1, 0), JS_FS_END
  };
  static const JSFunctionSpec generator_methods[] = {
    JS_FN("set_parameter", generator_parameter, 2, 0), JS_FS_END
  };
  JS::RootedObject drawing(cx, JS_NewObjectWithGivenProto(cx, nullptr, base));
  return drawing && add_drawing_methods(cx, drawing) && JS_DefineFunctions(cx, drawing, drawing_methods) &&
    JS_InitClass(cx, global, &geometry_class, drawing, "GeometryLayer",
      construct<Artwork::geometry, &geometry_class>, 2, nullptr, geometry_methods, nullptr, nullptr) &&
    JS_InitClass(cx, global, &vector_class, drawing, "VectorLayer",
      construct<Artwork::vector, &vector_class>, 2, nullptr, nullptr, nullptr, nullptr) &&
    JS_InitClass(cx, global, &text_class, base, "TextLayer",
      construct<Artwork::text, &text_class>, 0, nullptr, text_methods, nullptr, nullptr) &&
    JS_InitClass(cx, global, &generator_class, base, "GeneratorLayer",
      construct<Artwork::generator, &generator_class>, 3, nullptr, generator_methods, nullptr, nullptr);
}
}
