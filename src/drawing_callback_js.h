#pragma once

#include <callbacks_js.h>
#include <js/Promise.h>

namespace freej_drawing_js {

// The layer's write guard stays active through result validation. The target
// must expire earlier because even reading "then" can re-enter the script.
template<class Scope>
bool call(JSContext *cx, JS::HandleObject target, JS::HandleValue callback, Scope &scope) {
  JS::RootedValue argument(cx, JS::ObjectValue(*target)), result(cx);
  {
    struct Expire {
      JS::HandleObject target;
      ~Expire() { JS::SetReservedSlot(target, 0, JS::UndefinedValue()); }
    } expire{target};
    JS::SetReservedSlot(target, 0, JS::PrivateValue(&scope));
    if (!JS::Call(cx, JS::UndefinedHandleValue, callback, JS::HandleValueArray(argument), &result))
      return false;
  }
  if (result.isObject()) {
    JS::RootedObject object(cx, &result.toObject());
    if (JS::IsPromiseObject(object)) JS_ERROR("draw callbacks must finish synchronously");
    JS::RootedValue then(cx);
    if (!JS_GetProperty(cx, object, "then", &then)) return false;
    if (then.isObject() && JS::IsCallable(&then.toObject())) JS_ERROR("draw callbacks must finish synchronously");
  }
  if (scope.failed) JS_ERROR("drawing contains a rejected operation");
  return true;
}

} // namespace freej_drawing_js
