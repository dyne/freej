#include "show_host.h"
#include "../image_analysis_js.h"
#include <callbacks_js.h>
#include <js/Object.h>
#include <js/PropertyAndElement.h>
#include <js/PropertySpec.h>
namespace freej_windows {
namespace {
const JSClass movie_class={"MovieLayer",JSCLASS_HAS_RESERVED_SLOTS(1), &freej_wrapper_ops};
const JSClass image_class={"ImageLayer",JSCLASS_HAS_RESERVED_SLOTS(1), &freej_wrapper_ops};
template<bool Image> bool construct_layer(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp);
  return script_call(cx,[&] {
    if (argc!=1) { JS_ReportErrorASCII(cx,"Windows MovieLayer/ImageLayer requires one local filename"); return false; }
    std::string file;
    if (!js_get_string(cx,args[0],file)) return false;
    JS::RootedObject object(cx,JS_NewObjectForConstructor(cx,Image ? &image_class : &movie_class,args));
    if (!object) return false;
    auto *layer=show_owner(cx).load(Image,file);
    js_set_private(object, layer);
    root_object(cx,object); args.rval().setObject(*object); return true;
  });
}
bool analyze_binding(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc,vp);
  return script_call(cx,[&] {
    if (!args.thisv().isObject() || JS::GetClass(&args.thisv().toObject()) != &image_class)
      JS_ERROR("analyze requires an ImageLayer");
    auto *layer = layer_object(cx,args.thisv());
    return layer && freej_image::describe(cx,show_owner(cx).snapshot(layer),argc,args,args.rval());
  });
}
template<bool Start> bool start_binding(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp);
  return script_call(cx,[&] {
    auto *layer=layer_object(cx,args.thisv()); if (!layer) return false;
    show_owner(cx).start(layer,Start); args.rval().setUndefined(); return true;
  });
}
bool place_binding(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp);
  return script_call(cx,[&] {
    auto *layer=layer_object(cx,args.thisv()); if (!layer) return false;
    freej_show::Placement placement;
    if (!freej_show::placement(cx,argc,args,placement)) return false;
    show_owner(cx).place(layer,placement); args.rval().setUndefined(); return true;
  });
}
bool position_binding(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  return script_call(cx, [&] {
    auto *layer = layer_object(cx, args.thisv());
    if (!layer) return false;
    int32_t x, y;
    if (argc != 2 || !js_get_int(cx, args[0], x) || !js_get_int(cx, args[1], y) ||
        x < -16777216 || x > 16777216 || y < -16777216 || y > 16777216)
      JS_ERROR("set_position requires two pixel coordinates");
    show_owner(cx).move(layer, x, y);
    args.rval().setUndefined();
    return true;
  });
}
bool blit_binding(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp);
  return script_call(cx,[&] {
    auto *layer=layer_object(cx,args.thisv()); if (!layer) return false;
    std::string operation;
    if (!argc || !js_get_string(cx,args[0],operation)) return false;
    show_owner(cx).blit(layer,operation); args.rval().setUndefined(); return true;
  });
}
bool filter_binding(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp);
  return script_call(cx,[&] {
    auto *layer=layer_object(cx,args.thisv()); if (!layer) return false;
    if (!argc) { JS_ReportErrorASCII(cx,"add_filter requires a Filter"); return false; }
    auto filter=filter_object(cx,args[0]);
    if (!filter || !freej_show::unary_filter(cx,filter.get())) return false;
    show_owner(cx).add_filter(layer,filter); args.rval().setUndefined(); return true;
  });
}
template<bool Height> bool dimension_binding(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp);
  return script_call(cx,[&] {
    auto *layer=layer_object(cx,args.thisv());if(!layer)return false;
    args.rval().setInt32(show_owner(cx).dimension(layer,Height));return true;
  });
}
}
bool register_layers(JSContext *cx,JS::HandleObject global) {
  static const JSFunctionSpec image_methods[]={JS_FN("analyze",analyze_binding,0,0),JS_FS_END};
  static const JSFunctionSpec methods[]={JS_FN("start",start_binding<true>,0,0),JS_FN("stop",start_binding<false>,0,0),
    JS_FN("activate",start_binding<true>,0,0),JS_FN("deactivate",start_binding<false>,0,0),
    JS_FN("place",place_binding,1,0),JS_FN("set_position",position_binding,2,0),JS_FN("set_blit",blit_binding,1,0),JS_FN("add_filter",filter_binding,1,0),JS_FS_END};
  static const JSPropertySpec properties[]={JS_PSG("w",dimension_binding<false>,JSPROP_ENUMERATE),
    JS_PSG("h",dimension_binding<true>,JSPROP_ENUMERATE),JS_PS_END};
  JS::RootedObject base(cx, JS_NewPlainObject(cx));
  return base && JS_DefineFunctions(cx, base, methods) && JS_DefineProperties(cx, base, properties) &&
    JS_InitClass(cx,global,&movie_class,base,"MovieLayer",construct_layer<false>,1,nullptr,nullptr,nullptr,nullptr) &&
    JS_InitClass(cx,global,&image_class,base,"ImageLayer",construct_layer<true>,1,nullptr,image_methods,nullptr,nullptr) &&
    register_artwork(cx, global, base) && register_show_svg(cx, global, base);
}
}
