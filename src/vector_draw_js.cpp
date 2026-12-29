#include "vector_draw_js.h"
#include "engine/frame_diagnostics.h"
#ifdef WITH_CAIRO

#include "drawing_callback_js.h"
#include "editor/geometry_cue.h"
#include "vector_binding_js.h"
#include "vector_effect_group.h"
#include <cairo_layer.h>
#include <js/JSON.h>
#include <js/GCAPI.h>
#include <cmath>
#include <limits>

namespace {

struct DrawingScope;
thread_local DrawingScope *active_drawing = nullptr;
const JSClass target_class = {"VectorDrawing", JSCLASS_HAS_RESERVED_SLOTS(1)};

struct DrawingScope {
  CairoLayer &layer;
  DrawingScope *previous = active_drawing;
  std::unique_ptr<VectorPainter> painter;
  DrawingScope *parent;
  std::size_t operations = 0, effect_pixels = 0;
  bool failed = false, suspended = false;

  explicit DrawingScope(CairoLayer &layer, DrawingScope *parent = nullptr)
    : layer(layer), parent(parent) {
    active_drawing = this;
  }
  ~DrawingScope() {
    active_drawing = previous;
  }
  bool prepare(bool clears_canvas) {
    auto &total = parent ? parent->operations : operations;
    if (++total > freej_vector_js::operation_limit) return false;
    if (!painter) painter = layer.begin_drawing(clears_canvas);
    return bool(painter);
  }
  template<class Paint>
  bool apply(Paint paint, bool clear_first) {
    return prepare(clear_first) && paint(*painter);
  }
  cairo_t *style() const { return painter ? painter->context() : layer.cairo; }
};

DrawingScope *drawing_scope(JSContext *cx, JS::HandleObject object) {
  auto *scope = JS::GetClass(object) == &target_class
    ? JS::GetMaybePtrFromReservedSlot<DrawingScope>(object, 0) : nullptr;
  if (!scope) JS_ReportErrorASCII(cx, "drawing target is outside its callback");
  if (scope && scope->suspended) {
    scope->failed = true;
    JS_ReportErrorASCII(cx, "use the effect group callback target inside effectGroup()");
    return nullptr;
  }
  return scope;
}

template<VectorOp op, bool legacy_color = false>
JS(target_method) {
  auto *scope = drawing_scope(cx, obj);
  if (!scope) return false;
  try {
    if (freej_vector_js::execute(cx, op, argv, *scope, legacy_color)) return true;
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
  }
  scope->failed = true;
  if (JS_IsExceptionPending(cx)) return false;
  JS_ReportErrorUTF8(cx, "invalid VectorLayer drawing operation: %s", vector_spec(op).name.data());
  return false;
}

JS(target_path) {
  auto *scope = drawing_scope(cx, obj);
  if (!scope) return false;
  if (freej_path_js::create(cx, obj, argc, argv, rval)) return true;
  scope->failed = true;
  return false;
}

template<VectorOp op, bool set>
bool style_property(JSContext *cx, unsigned argc, JS::Value *frame) {
  auto args = JS::CallArgsFromVp(argc, frame);
  if (!args.thisv().isObject()) JS_ERROR("expected scoped VectorLayer drawing target");
  JS::RootedObject target(cx, &args.thisv().toObject());
  if constexpr (set) {
    args.rval().setUndefined();
    return target_method<op>(cx, target, argc, args, args.rval());
  }
  auto *scope = drawing_scope(cx, target);
  if (!scope) return false;
  if constexpr (op == VectorOp::line_width) args.rval().setDouble(cairo_get_line_width(scope->style()));
  if constexpr (op == VectorOp::fill_rule) args.rval().setInt32(cairo_get_fill_rule(scope->style()));
  if constexpr (op == VectorOp::line_cap) {
    const char *names[] = {"butt", "round", "square"};
    auto *name = JS_NewStringCopyZ(cx, names[cairo_get_line_cap(scope->style())]);
    if (!name) return false;
    args.rval().setString(name);
  }
  if constexpr (op == VectorOp::line_join) {
    const char *names[] = {"miter", "round", "bevel"};
    auto *name = JS_NewStringCopyZ(cx, names[cairo_get_line_join(scope->style())]);
    if (!name) return false;
    args.rval().setString(name);
  }
  if constexpr (op == VectorOp::miter_limit)
    args.rval().setDouble(cairo_get_miter_limit(scope->style()));
  if constexpr (op == VectorOp::dash_offset) {
    double offset = 0;
    cairo_get_dash(scope->style(), nullptr, &offset);
    args.rval().setDouble(offset);
  }
  return true;
}

JS(target_effect_group);

const JSFunctionSpec target_methods[] = {
  JS_FN("effectGroup", js_method<target_effect_group>, 2, 0),
  JS_FN("set_color", (js_method<target_method<VectorOp::color, true>>), 1, 0),
  JS_FN("path", js_method<target_path>, 0, 0),
  JS_FS_END
};

#define VECTOR_STYLE(name, op) JS_PSGS(name, (style_property<VectorOp::op, false>), (style_property<VectorOp::op, true>), JSPROP_ENUMERATE | JSPROP_PERMANENT)
const JSPropertySpec target_styles[] = {
  VECTOR_STYLE("fillStyle", fill_rule),
  VECTOR_STYLE("fillRule", fill_rule),
  VECTOR_STYLE("lineWidth", line_width),
  VECTOR_STYLE("lineCap", line_cap),
  VECTOR_STYLE("lineJoin", line_join),
  VECTOR_STYLE("miterLimit", miter_limit),
  VECTOR_STYLE("dashOffset", dash_offset),
  JS_PS_END
};
#undef VECTOR_STYLE

JSObject *new_target(JSContext *cx) {
  JS::RootedObject target(cx, JS_NewObject(cx, &target_class));
  if (!target || !freej_vector_js::define_operations(cx, target, []<VectorOp op>() -> JSNative {
        return js_method<target_method<op>>;
      }) || !JS_DefineFunctions(cx, target, target_methods) ||
      !JS_DefineProperties(cx, target, target_styles))
    return nullptr;
  return target;
}

bool group_controls(JSContext *cx, JS::HandleObject options, freej_edit::Json &controls) {
  JS::RootedValue value(cx);
  if (!JS_GetProperty(cx, options, "controls", &value)) return false;
  if (value.isUndefined()) return true;
  if (!value.isObject()) JS_ERROR("effectGroup controls must be a pN object");
  JS::RootedString encoded(cx);
  struct Writer { JSContext *cx; JS::RootedString &out; } writer{cx, encoded};
  auto write = [](const char16_t *chars, uint32_t length, void *data) {
    auto &writer = *static_cast<Writer *>(data);
    if (length > 16384) {
      JS_ReportErrorASCII(writer.cx, "effectGroup controls exceed 16 KiB");
      return false;
    }
    writer.out = JS_NewUCStringCopyN(writer.cx, chars, length);
    return bool(writer.out);
  };
  if (!JS_Stringify(cx, &value, nullptr, JS::UndefinedHandleValue, write, &writer)) return false;
  if (!encoded) JS_ERROR("effectGroup controls must serialize to a pN object");
  std::string text;
  if (!js_get_string(cx, JS::StringValue(encoded), text)) return false;
  controls = freej_edit::Json::parse(text);
  return true;
}

bool group_number(JSContext *cx, JS::HandleObject options, const char *name,
                  double minimum, double maximum, double &out) {
  JS::RootedValue value(cx);
  if (!JS_GetProperty(cx, options, name, &value)) return false;
  if (value.isUndefined()) return true;
  if (!value.isNumber() || !(value.toNumber() >= minimum && value.toNumber() <= maximum)) {
    JS_ReportErrorUTF8(cx, "effectGroup %s is out of range", name);
    return false;
  }
  out = value.toNumber();
  return true;
}

bool group_draw(JSContext *cx, DrawingScope &parent, JS::HandleValue callback,
                std::unique_ptr<VectorPainter> painter) {
  if (!painter) JS_ERROR("could not allocate padded effect group");
  JS::RootedObject target(cx, new_target(cx));
  if (!target) return false;
  DrawingScope scope(parent.layer, &parent);
  scope.painter = std::move(painter);
  if (!freej_drawing_js::call(cx, target, callback, scope)) return false;
  if (parent.failed || !scope.painter->complete())
    JS_ERROR("effectGroup contains a rejected or incomplete drawing operation");
  return true;
}

bool effect_group(JSContext *cx, DrawingScope &scope, JS::HandleObject options, JS::HandleValue callback) {
  std::string plugin;
  JS::RootedValue id(cx), mask(cx);
  if (!JS_GetProperty(cx, options, "plugin", &id) || !JS_GetProperty(cx, options, "mask", &mask))
    return false;
  if (!id.isString()) JS_ERROR("effectGroup requires a stable plugin ID");
  if (!js_get_string(cx, id, plugin)) return false;
  if (plugin.empty()) JS_ERROR("effectGroup requires a stable plugin ID");
  if (!mask.isUndefined() && (!mask.isObject() || !JS::IsCallable(&mask.toObject())))
    JS_ERROR("effectGroup mask must be a synchronous drawing callback");
  double padding = 16, opacity = 1, seconds = 0, ink = -1;
  if (!group_number(cx, options, "padding", 0, 128, padding) ||
      !group_number(cx, options, "opacity", 0, 1, opacity) ||
      !group_number(cx, options, "time", 0, std::numeric_limits<double>::max(), seconds) ||
      !group_number(cx, options, "tint", 0, 0xffffffffu, ink))
    return false;
  if (std::trunc(padding) != padding || std::trunc(ink) != ink)
    JS_ERROR("effectGroup padding and packed RGBA tint must be integers");
  freej_edit::Json controls = freej_edit::Json::Object{};
  if (!group_controls(cx, options, controls)) return false;

  const unsigned width = scope.layer.geo.w, height = scope.layer.geo.h;
  const auto w = IsolatedEffect::padded_size(width, padding), h = IsolatedEffect::padded_size(height, padding);
  if (w > IsolatedEffect::max_dimension || h > IsolatedEffect::max_dimension)
    JS_ERROR("effectGroup padded dimensions must fit within 2048 by 2048");
  constexpr std::size_t pixel_budget = 32u * 1024 * 1024;
  const auto cost = std::size_t(w) * h * (mask.isUndefined() ? 1 : 2);
  if (cost > pixel_budget - scope.effect_pixels)
    JS_ERROR("effectGroup exceeds the draw callback's pixel budget");
  scope.effect_pixels += cost;
  if (scope.failed || !scope.prepare(false)) JS_ERROR("could not prepare effectGroup destination");
  auto *style = scope.painter->context();
  auto &group = scope.layer.effect_group();
  if (!group_draw(cx, scope, callback, group.begin(width, height, padding, style))) return false;
  group.filter(plugin, controls, seconds, opacity, ink < 0 ? std::nullopt : std::optional<std::uint32_t>(ink));
  if (!mask.isUndefined() &&
      !group_draw(cx, scope, mask, group.begin(width, height, padding, style, true)))
    return false;
  if (!group.paint(style, !mask.isUndefined())) JS_ERROR("could not composite VectorLayer effectGroup");
  return true;
}

JS(target_effect_group) {
  auto *scope = drawing_scope(cx, obj);
  if (!scope) return false;
  if (scope->parent || argc != 2 || !argv[0].isObject() ||
      !argv[1].isObject() || !JS::IsCallable(&argv[1].toObject())) {
    scope->failed = true;
    JS_ERROR("effectGroup requires options and a synchronous callback on the draw target");
  }
  JS::RootedObject options(cx, &argv[0].toObject());
  scope->suspended = true;
  bool ok = false;
  try {
    ok = effect_group(cx, *scope, options, argv[1]);
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
  } catch (const std::exception &error) {
    JS_ReportErrorUTF8(cx, "%s", error.what());
  }
  scope->suspended = false;
  if (!ok) scope->failed = true;
  return ok;
}

} // namespace

bool vector_canvas_write_allowed(JSContext *cx, CairoLayer &layer) {
  for (auto *scope = active_drawing; scope; scope = scope->previous) {
    if (&scope->layer == &layer) {
      scope->failed = true;
      JS_ERROR("use the scoped drawing target inside draw()");
    }
  }
  return true;
}

JS(vector_layer_draw) {
  freej_engine::observation::Phase callback(freej_engine::observation::Stage::native_callback);
  GET_LAYER(CairoLayer);
  if (!vector_canvas_write_allowed(cx, *lay)) return false;
  if (argc != 1 || !argv[0].isObject() || !JS::IsCallable(&argv[0].toObject()))
    JS_ERROR("draw requires one synchronous callback");
  JS::RootedObject target(cx, new_target(cx));
  if (!target) return false;
  DrawingScope scope(*lay);
  if (!freej_drawing_js::call(cx, target, argv[0], scope)) return false;
  if (scope.painter && !lay->publish_drawing(*scope.painter))
    JS_ERROR("could not publish drawing (ensure save and restore are balanced)");
  return true;
}

JS(vector_layer_rgba) {
  GET_LAYER(CairoLayer);
  std::string alpha;
  if (argc != 1) JS_ERROR("rgba requires straight or premultiplied alpha");
  if (!js_get_string(cx, argv[0], alpha)) return false;
  if (alpha != "straight" && alpha != "premultiplied")
    JS_ERROR("rgba requires straight or premultiplied alpha");

  return freej_vector_js::snapshot(cx, rval, lay->geo.w, lay->geo.h, alpha,
      freej_vector_js::SnapshotOrder::dimensions_first, [&](std::uint8_t *bytes, bool premultiplied) {
        lay->copy_rgba(bytes, premultiplied);
      });
}

JS(vector_layer_export_cue) {
  if (argc != 2)
    JS_ERROR("exportCue requires a project-relative path and a JSON cue string");
  std::string path, text;
  if (!js_get_string(cx, argv[0], path) || !js_get_string(cx, argv[1], text)) return false;
  try {
    const auto digest = freej_edit::export_geometry_cue(freej_edit::geometry_cue_path(path), text,
                                                       freej_edit::CueKind::vector);
    JS::RootedString result(cx, JS_NewStringCopyN(cx, digest.data(), digest.size()));
    if (!result) return false;
    rval.setString(result);
    return true;
  } catch (const std::exception &error) {
    JS_ReportErrorUTF8(cx, "%s", error.what());
    return false;
  }
}

JS(vector_layer_cue_frame) {
  GET_LAYER(CairoLayer);
  if (!vector_canvas_write_allowed(cx, *lay)) return false;
  if (argc != 4) JS_ERROR("cueFrame requires path, SHA-256 identity, frame and layer indices");
  std::string path, digest;
  if (!js_get_string(cx, argv[0], path) || !js_get_string(cx, argv[1], digest)) return false;
  double frame, layer;
  if (!js_get_double(cx, argv[2], frame) || !js_get_double(cx, argv[3], layer)) return false;
  if (frame < 0 || frame > 4095 || layer < 0 || layer > 7 || std::trunc(frame) != frame || std::trunc(layer) != layer)
    JS_ERROR("expected bounded frame and layer indices");
  try {
    const auto cue = freej_edit::load_geometry_cue(freej_edit::geometry_cue_path(path), digest);
    if (cue.kind != freej_edit::CueKind::vector || lay->geo.w != cue.width || lay->geo.h != cue.height)
      JS_ERROR("expected a vector cue matching the VectorLayer canvas");
    auto painter = lay->begin_drawing(true, false);
    if (!painter || !cue.paint_vector(frame, layer, *painter) || !lay->publish_drawing(*painter))
      JS_ERROR("could not publish vector cue frame");
    return true;
  } catch (const std::exception &error) {
    JS_ReportErrorUTF8(cx, "%s", error.what());
    return false;
  }
}

#endif
