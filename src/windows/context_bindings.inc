#include "show_host.h"
#include "../engine/frame_diagnostics.h"
#include <callbacks_js.h>
#include <js/PropertyAndElement.h>
#include <js/PropertySpec.h>
#include <iostream>
namespace freej_windows {
namespace {
bool run_binding(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp);
  return script_call(cx,[&] {
    double seconds;
    if (!freej_show::duration(cx,argc,args,seconds)) return false;
    {
      freej_engine::observation::Phase native(freej_engine::observation::Stage::native_callback);
      show_owner(cx).run(seconds);
    }
    args.rval().setUndefined(); freej_engine::observation::returned();
    show_owner(cx).released(); return true;
  });
}
bool add_binding(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp);
  return script_call(cx,[&] {
    if (!argc) { JS_ReportErrorASCII(cx,"add_layer requires a Layer"); return false; }
    auto *layer=layer_object(cx,args[0]); if (!layer) return false;
    show_owner(cx).attach(layer); args.rval().setBoolean(true); return true;
  });
}
bool quit_binding(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp);
  show_owner(cx).quit(); args.rval().setUndefined(); return true;
}
const JSClass screen_class = {"Screen"};
bool screen_binding(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  auto *screen = JS_NewObjectForConstructor(cx, &screen_class, args);
  if (!screen) return false;
  args.rval().setObject(*screen);
  return true;
}
template<bool Height>
bool canvas_binding(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  return script_call(cx, [&] {
    args.rval().setInt32(show_owner(cx).canvas_dimension(Height));
    return true;
  });
}
bool unavailable(JSContext *cx,unsigned,JS::Value *) {
  JS_ReportErrorASCII(cx,"this API is unavailable in the Windows host"); return false;
}
bool fps_binding(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  return script_call(cx, [&] {
    double fps;
    if (argc != 1) JS_ERROR("set_fps requires one frame rate");
    if (!js_get_double(cx, args[0], fps)) return false;
    show_owner(cx).set_fps(fps);
    args.rval().setUndefined();
    return true;
  });
}
template<bool Clear>
bool clear_binding(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  return script_call(cx, [&] {
    show_owner(cx).set_clear(Clear);
    args.rval().setUndefined();
    return true;
  });
}
bool echo_binding(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  if (argc) {
    JS::RootedString string(cx, JS::ToString(cx, args[0]));
    std::string text;
    if (!string || !js_get_string(cx, JS::StringValue(string), text)) return false;
    std::cout << text << '\n';
  }
  args.rval().setUndefined();
  return true;
}
bool gc_binding(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp); JS_GC(cx); args.rval().setUndefined(); return true;
}
}
bool register_context(JSContext *cx,JS::HandleObject global) {
  static const JSFunctionSpec functions[]={JS_FN("run",run_binding,1,0),JS_FN("cafudda",run_binding,1,0),
    JS_FN("analyze_rgba",freej_image::analyze_rgba,1,0),
    JS_FN("add_layer",add_binding,1,0),JS_FN("quit",quit_binding,0,0),JS_FN("gc",gc_binding,0,0),
    JS_FN("get_width",canvas_binding<false>,0,0), JS_FN("get_height",canvas_binding<true>,0,0),JS_FN("CamLayer",unavailable,0,0),
    JS_FN("set_fps",fps_binding,1,0), JS_FN("set_clear_all",clear_binding<true>,0,0),
    JS_FN("unset_clear_all",clear_binding<false>,0,0), JS_FN("echo",echo_binding,1,0),
    JS_FN("BlenderLayer",unavailable,0,0),JS_FN("AudioJack",unavailable,0,0),JS_FN("VideoEncoder",unavailable,0,0),JS_FS_END};
  static const JSFunctionSpec screen_methods[] = {JS_FN("add_layer", add_binding, 1, 0), JS_FS_END};
  return JS_DefineFunctions(cx,global,functions) &&
    JS_InitClass(cx, global, &screen_class, nullptr, "Screen", screen_binding, 0,
                 nullptr, screen_methods, nullptr, nullptr);
}
}
