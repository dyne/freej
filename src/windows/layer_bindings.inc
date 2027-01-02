#include "show_host.h"
#include <cmath>
#include "../image_analysis_js.h"
#include <callbacks_js.h>
#include <js/Object.h>
#include <js/PropertyAndElement.h>
#include <js/PropertySpec.h>

namespace freej_show::object_host {
using freej_windows::layer_object;
using freej_windows::script_call;
using freej_windows::show_owner;

NativeLayer *layer(JSContext *cx, JS::HandleValue value, Receiver) {
  return layer_object(cx, value);
}

bool change_activity(JSContext *cx, NativeLayer &layer, LayerAction action) {
  return script_call(cx, [&] {
    show_owner(cx).start(&layer, action == LayerAction::start || action == LayerAction::activate);
    return true;
  });
}

bool move(JSContext *cx, NativeLayer &layer, int x, int y) {
  return script_call(cx, [&] {
    show_owner(cx).move(&layer, x, y);
    return true;
  });
}

bool place(JSContext *cx, NativeLayer &layer, const Placement &placement) {
  return script_call(cx, [&] {
    show_owner(cx).place(&layer, placement);
    return true;
  });
}

bool blit(JSContext *cx, NativeLayer &layer, const std::string &operation) {
  return script_call(cx, [&] {
    show_owner(cx).blit(&layer, operation);
    return true;
  });
}

bool attach_filter(JSContext *cx, NativeLayer &layer, const FilterReference &filter) {
  return script_call(cx, [&] {
    show_owner(cx).add_filter(&layer, filter);
    return true;
  });
}

bool dimension(JSContext *cx, NativeLayer &layer, bool height, int &value) {
  return script_call(cx, [&] {
    value = show_owner(cx).dimension(&layer, height);
    return true;
  });
}
}

namespace freej_windows {
namespace {
const JSClass movie_class={"MovieLayer",JSCLASS_HAS_RESERVED_SLOTS(1), &freej_wrapper_ops};
const JSClass image_class={"ImageLayer",JSCLASS_HAS_RESERVED_SLOTS(1), &freej_wrapper_ops};
bool freeze_image(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp);
  return script_call(cx,[&] {
    auto *layer=static_cast<ShowLayer*>(js_get_native(cx,args.thisv(),&image_class));
    if (!layer) JS_ERROR("freeze requires an ImageLayer");
    if (argc!=1 || !args[0].isNumber() || !std::isfinite(args[0].toNumber()) || args[0].toNumber()<0)
      JS_ERROR("freeze requires a finite nonnegative time in seconds");
    JS::RootedObject object(cx,js_new_wrapper(cx,&image_class));
    if (!object) return false;
    js_set_private(object,show_owner(cx).freeze(layer,args[0].toNumber()));
    root_object(cx,object);
    args.rval().setObject(*object);
    return true;
  });
}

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
}
}

bool freej_show::object_host::image_snapshot(
    JSContext *cx, JS::HandleValue value, freej_image::Image &image) {
  if (!value.isObject() || JS::GetClass(&value.toObject()) != &freej_windows::image_class) {
    JS_ReportErrorUTF8(cx, "in function 'operator()': 'analyze requires an ImageLayer'");
    return false;
  }
  auto *layer = freej_windows::layer_object(cx, value);
  return layer && freej_windows::script_call(cx, [&] {
    image = freej_windows::show_owner(cx).snapshot(layer);
    return true;
  });
}

namespace freej_windows {
bool register_layers(JSContext *cx, JS::HandleObject global) {
  JS::RootedObject base(cx, JS_NewPlainObject(cx));
  if (!base || !freej_show::register_layer_members(cx, base) ||
      !JS_InitClass(cx, global, &movie_class, base, "MovieLayer", construct_layer<false>, 1,
                 nullptr, nullptr, nullptr, nullptr)) return false;
  JS::RootedObject image(cx, JS_InitClass(cx, global, &image_class, base, "ImageLayer", construct_layer<true>, 1,
                 nullptr, freej_show::image_analysis_methods, nullptr, nullptr));
  return image && JS_DefineFunction(cx,image,"freeze",freeze_image,1,0) &&
    register_artwork(cx, global, base) && register_show_svg(cx, global, base);
}
}
