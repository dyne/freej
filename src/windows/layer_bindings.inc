#include "show_host.h"
#include <js/Object.h>
#include <js/PropertyAndElement.h>
#include <js/PropertySpec.h>
namespace freej_windows {
namespace {
const JSClass movie_class={"MovieLayer",JSCLASS_HAS_RESERVED_SLOTS(1)};
const JSClass image_class={"ImageLayer",JSCLASS_HAS_RESERVED_SLOTS(1)};
template<bool Image> bool construct_layer(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp);
  return script_call(cx,[&] {
    if (argc!=1) { JS_ReportErrorASCII(cx,"Windows MovieLayer/ImageLayer requires one local filename"); return false; }
    std::string file;
    if (!js_get_string(cx,args[0],file)) return false;
    JS::RootedObject object(cx,JS_NewObjectForConstructor(cx,Image ? &image_class : &movie_class,args));
    if (!object) return false;
    auto *layer=show_owner(cx).load(Image,file);
    JS::SetReservedSlot(object,0,JS::PrivateValue(layer));
    root_object(cx,object); args.rval().setObject(*object); return true;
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
  static const JSFunctionSpec methods[]={JS_FN("start",start_binding<true>,0,0),JS_FN("stop",start_binding<false>,0,0),
    JS_FN("activate",start_binding<true>,0,0),JS_FN("deactivate",start_binding<false>,0,0),
    JS_FN("place",place_binding,1,0),JS_FN("set_blit",blit_binding,1,0),JS_FN("add_filter",filter_binding,1,0),JS_FS_END};
  static const JSPropertySpec properties[]={JS_PSG("w",dimension_binding<false>,JSPROP_ENUMERATE),
    JS_PSG("h",dimension_binding<true>,JSPROP_ENUMERATE),JS_PS_END};
  return JS_InitClass(cx,global,&movie_class,nullptr,"MovieLayer",construct_layer<false>,1,properties,methods,nullptr,nullptr) &&
    JS_InitClass(cx,global,&image_class,nullptr,"ImageLayer",construct_layer<true>,1,properties,methods,nullptr,nullptr);
}
}
