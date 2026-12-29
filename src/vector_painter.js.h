#pragma once
#include "vector_painter.commands.h"
#include <jsapi.h>
#include <js/Array.h>
#include <js/CharacterEncoding.h>
#include <js/PropertyDescriptor.h>
#include <cmath>

namespace freej_vector_js {
// Do not run getters or accept inherited entries when decoding an array.
inline bool element(JSContext *cx, JS::HandleObject array, uint32_t index, JS::MutableHandleValue value) {
  JS::RootedId id(cx);
  JS::Rooted<mozilla::Maybe<JS::PropertyDescriptor>> desc(cx);
  if (!JS_IndexToId(cx, index, &id) || !JS_GetOwnPropertyDescriptorById(cx, array, id, &desc) ||
      desc.get().isNothing() || !desc.get()->isDataDescriptor()) return false;
  value.set(desc.get()->value());
  return true;
}

inline bool number(JS::HandleValue value, double &out) {
  if (!value.isNumber()) return false;
  out = value.toNumber();
  return std::isfinite(out);
}

// Shared by the native callback hosts and the exception-free WASI reactor.
inline bool argument(JSContext *cx, VectorCommand &command, unsigned index, JS::HandleValue value) {
  if (freej_vector::dash_argument(command.op, index)) {
    bool array;
    if (!JS::IsArrayObject(cx, value, &array) || !array) return false;
    JS::RootedObject pattern(cx, &value.toObject());
    uint32_t count;
    if (!JS::GetArrayLength(cx, pattern, &count) || count > freej_vector::dash_limit) return false;
    command.dashes.resize(count);
    JS::RootedValue item(cx);
    for (uint32_t i = 0; i < count; ++i)
      if (!element(cx, pattern, i, &item) || !number(item, command.dashes[i])) return false;
    return true;
  }
  if (!value.isString()) return number(value, command.args[index]);
  if (index != 0) return false;
  JS::RootedString name(cx, value.toString());
  JS::Rooted<JSLinearString *> linear(cx, JS_EnsureLinearString(cx, name));
  if (!linear) return false;
  auto bytes = JS_EncodeStringToUTF8(cx, name);
  if (!bytes) return false;
  const auto style = vector_style_value(command.op, {bytes.get(), JS::GetDeflatedUTF8StringLength(linear)});
  if (!style) return false;
  command.args[index] = *style;
  return true;
}
} // namespace freej_vector_js
