#include "show_host.h"
#include <js/PropertyAndElement.h>
#include <js/PropertySpec.h>
#include <iostream>

namespace freej_show::global_host {
using freej_windows::script_call;
using freej_windows::show_owner;
using freej_windows::layer_object;

Compatibility compatibility() { return Compatibility::duration; }

bool can_run(JSContext *cx) { return freej_windows::can_run(cx); }

bool run(JSContext *cx, double seconds) {
  return script_call(cx, [&] {
    {
      freej_engine::observation::Phase native(freej_engine::observation::Stage::native_callback);
      show_owner(cx).run(seconds);
    }
    show_owner(cx).released();
    freej_engine::observation::returned();
    return true;
  });
}

bool attach_layer(JSContext *cx, JS::HandleValue value, bool &attached) {
  return script_call(cx, [&] {
    auto *layer = layer_object(cx, value);
    if (!layer)
      return false;
    show_owner(cx).attach(layer);
    attached = true;
    return true;
  });
}

bool quit(JSContext *cx) {
  show_owner(cx).quit();
  return true;
}

bool dimension(JSContext *cx, bool height, int &value) {
  return script_call(cx, [&] {
    value = show_owner(cx).canvas_dimension(height);
    return true;
  });
}

bool set_rate(JSContext *cx, double fps) {
  return script_call(cx, [&] {
    show_owner(cx).set_fps(fps);
    return true;
  });
}

bool set_clear(JSContext *cx, bool clear) {
  return script_call(cx, [&] {
    show_owner(cx).set_clear(clear);
    return true;
  });
}

void echo(JSContext *cx, const std::string &text) {
  auto &stream = show_owner(cx).clock().end >= 0 ? std::cerr : std::cout;
  stream << text << '\n';
}
}

namespace freej_windows {
namespace {
const JSClass screen_class = {"Screen"};
bool screen_binding(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  auto *screen = JS_NewObjectForConstructor(cx, &screen_class, args);
  if (!screen) return false;
  args.rval().setObject(*screen);
  return true;
}
bool unavailable(JSContext *cx, unsigned, JS::Value *) {
  JS_ReportErrorASCII(cx, "this API is unavailable in the Windows host");
  return false;
}
}

bool register_context(JSContext *cx, JS::HandleObject global) {
  static const JSFunctionSpec functions[] = {
    JS_FN("CamLayer", unavailable, 0, 0),
    JS_FN("BlenderLayer", unavailable, 0, 0),
    JS_FN("AudioJack", unavailable, 0, 0),
    JS_FN("VideoEncoder", unavailable, 0, 0),
    JS_FS_END
  };
  static const JSFunctionSpec screen_methods[] = {
    JS_FN("add_layer", freej_show::add_layer_binding, 1, 0), JS_FS_END
  };
  return JS_DefineFunctions(cx, global, functions) &&
    JS_InitClass(cx, global, &screen_class, nullptr, "Screen", screen_binding, 0,
                 nullptr, screen_methods, nullptr, nullptr);
}
}
