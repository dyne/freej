#pragma once

#include "engine/vector_diagnostics.h"
#include "geo_path_js.h"
#include <js/experimental/TypedData.h>
#include <utility>

namespace freej_vector_js {

inline constexpr std::size_t operation_limit = 65536;

inline bool read_value(JSContext *cx, JS::HandleValue value, VectorOp op, double &out) {
  if (!value.isString()) return js_get_double(cx, value, out);
  std::string name;
  if (!js_get_string(cx, value, name)) return false;
  const auto style = vector_style_value(op, name);
  if (!style) JS_ERROR("unknown vector style");
  out = *style;
  return true;
}

inline bool read_dash(JSContext *cx, JS::HandleValue value, std::vector<double> &out) {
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

// Decode before preparing a surface. Only a whole-canvas clear can discard
// the previous pixels. The host owns the painter and publishes on success.
template<class Target>
bool execute(JSContext *cx, VectorOp op, const JS::HandleValueArray &args, Target &target, bool legacy_color) {
  if (op == VectorOp::stroke && args.length() && args[0].isObject()) {
    freej_path_js::Stroke stroke;
    return args.length() <= 2 && freej_path_js::read_stroke(cx, args.length(), args, stroke) &&
      target.apply([&](VectorPainter &painter) {
        return painter.stroke_path(*stroke.path, stroke.end, stroke.offset, stroke.ink);
      }, false);
  }
  VectorCommand command{op};
  if (args.length() > command.args.size()) return false;
  command.count = args.length();
  for (unsigned i = 0; i < command.count; ++i) {
    if (op == VectorOp::line_dash && i == 0) {
      if (!read_dash(cx, args[i], command.dashes)) return false;
    } else if (!read_value(cx, args[i], op, command.args[i])) return false;
  }
  if (legacy_color && (command.count == 1 || command.count == 2)) {
    const auto grey = command.args[0];
    command.args = {grey, grey, grey, command.count == 1 ? 255.0 : command.args[1]};
    command.count = 4;
  }
  return target.apply([&](VectorPainter &painter) {
    return freej_engine::observation::apply_vector_command(painter, command);
  }, op == VectorOp::clear);
}

// Both hosts expose the painter's operation names and arities. Host-specific
// aliases, properties and receiver checks stay in the individual bindings.
template<class Resolve>
bool define_operations(JSContext *cx, JS::HandleObject object, Resolve resolve) {
  static const auto callbacks = [&]<std::size_t... I>(std::index_sequence<I...>) {
    return std::array<JSNative, sizeof...(I)>{resolve.template operator()<static_cast<VectorOp>(I)>()...};
  }(std::make_index_sequence<static_cast<unsigned>(VectorOp::blur_mask) + 1>{});
  for (const auto &spec : vector_ops()) {
    const auto index = static_cast<unsigned>(spec.op);
    if (index >= callbacks.size()) JS_ERROR("missing vector operation binding");
    if (!JS_DefineFunction(cx, object, spec.name.data(), callbacks[index], spec.min_args, 0))
      return false;
  }
  return true;
}

// Keep the observable property order of each host. Pixel conversion and
// synchronization belong to the layer. The returned array owns its bytes.
enum class SnapshotOrder { dimensions_first, pixels_first };

template<class Copy>
bool snapshot(JSContext *cx, JS::MutableHandleValue rval, int width, int height,
              const std::string &alpha, SnapshotOrder order, Copy copy) {
  JS::RootedObject pixels(cx, JS_NewUint8Array(cx, std::size_t(width) * height * 4));
  if (!pixels) return false;
  {
    JS::AutoCheckCannotGC no_gc;
    bool shared = false;
    copy(JS_GetUint8ArrayData(pixels, &shared, no_gc), alpha == "premultiplied");
  }
  JS::RootedObject result(cx, JS_NewPlainObject(cx));
  JS::RootedString mode(cx, JS_NewStringCopyN(cx, alpha.data(), alpha.size()));
  if (!result || !mode) return false;
  const auto dimensions = [&] {
    return JS_DefineProperty(cx, result, "width", width, JSPROP_ENUMERATE) &&
           JS_DefineProperty(cx, result, "height", height, JSPROP_ENUMERATE) &&
           JS_DefineProperty(cx, result, "stride", width * 4, JSPROP_ENUMERATE);
  };
  const auto data = [&] {
    return JS_DefineProperty(cx, result, "alpha", mode, JSPROP_ENUMERATE) &&
           JS_DefineProperty(cx, result, "pixels", pixels, JSPROP_ENUMERATE);
  };
  const bool ok = order == SnapshotOrder::dimensions_first ? dimensions() && data() : data() && dimensions();
  if (!ok) return false;
  rval.setObject(*result);
  return true;
}

} // namespace freej_vector_js
