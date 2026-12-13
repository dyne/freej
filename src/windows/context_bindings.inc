#include "show_host.h"
#include <js/PropertyAndElement.h>
#include <js/PropertySpec.h>
namespace freej_windows {
namespace {
bool run_binding(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp);
  return script_call(cx,[&] {
    double seconds;
    if (!freej_show::duration(cx,argc,args,seconds)) return false;
    show_owner(cx).run(seconds); args.rval().setUndefined(); return true;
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
bool unavailable(JSContext *cx,unsigned,JS::Value *) {
  JS_ReportErrorASCII(cx,"backend unavailable in Windows: device, text, geometry, SVG, PDF, Blender, encoder and controller APIs are not included"); return false;
}
bool gc_binding(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp); JS_GC(cx); args.rval().setUndefined(); return true;
}
}
bool register_context(JSContext *cx,JS::HandleObject global) {
  static const JSFunctionSpec functions[]={JS_FN("run",run_binding,1,0),JS_FN("cafudda",run_binding,1,0),
    JS_FN("add_layer",add_binding,1,0),JS_FN("quit",quit_binding,0,0),JS_FN("gc",gc_binding,0,0),
    JS_FN("Screen",unavailable,0,0),JS_FN("TextLayer",unavailable,0,0),JS_FN("CamLayer",unavailable,0,0),
    JS_FN("GeometryLayer",unavailable,0,0),JS_FN("VectorLayer",unavailable,0,0),JS_FN("GeneratorLayer",unavailable,0,0),
    JS_FN("BlenderLayer",unavailable,0,0),JS_FN("AudioJack",unavailable,0,0),JS_FN("VideoEncoder",unavailable,0,0),JS_FS_END};
  return JS_DefineFunctions(cx,global,functions);
}
}
