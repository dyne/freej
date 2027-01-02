#include "show_host.h"
#include <cmath>
#include "../image_analysis_js.h"
#include <callbacks_js.h>
#include <js/Object.h>
#include <jsfriendapi.h>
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
/// Keep portable effects separate from dynamically loaded frei0r providers.
bool set_native_effect(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp);
  return script_call(cx,[&] {
    auto *layer=layer_object(cx,args.thisv());
    if (!layer) return false;
    freej_engine::LiveEffect effect;
    if (argc<1 || argc>2) JS_ERROR("setNativeEffect requires an ID or null");
    if (!args[0].isNull()) {
      std::string id;
      if (!js_get_string(cx,args[0],id)) return false;
      if (id=="native:sobel") effect.operation=freej_ops::Operation::sobel;
      else if (id=="native:glow") effect.operation=freej_ops::Operation::glow;
      else JS_ERROR("expected native:sobel or native:glow");
    }
    if (argc==2) {
      if (effect.operation!=freej_ops::Operation::glow || !args[1].isObject())
        JS_ERROR("only native:glow accepts an options object");
      JS::RootedObject options(cx,&args[1].toObject()), prototype(cx);
      if (!JS_GetClassPrototype(cx,JSProto_Object,&prototype)) return false;
      if (!prototype || JS::GetClass(options)!=JS::GetClass(prototype))
        JS_ERROR("native:glow requires a plain options object");
      JS::RootedIdVector keys(cx);
      if (!js::GetPropertyKeys(cx,options,JSITER_OWNONLY | JSITER_SYMBOLS,&keys)) return false;
      auto &g=effect.glow;
      for (auto key : keys) {
        JS::RootedId prop(cx,key);
        JS::RootedValue name(cx),value(cx);
        std::string field;
        if (!JS_IdToValue(cx,prop,&name) || !js_get_string(cx,name,field) ||
            !JS_GetPropertyById(cx,options,prop,&value)) return false;
        if (!value.isNumber() || !(value.toNumber()>=0 && value.toNumber()<=0xffffff) ||
            value.toNumber()!=std::floor(value.toNumber())) JS_ERROR("expected integer glow control");
        const auto n=unsigned(value.toNumber());
        if (field=="radius") g.radius=n;
        else if (field=="threshold") g.threshold=n;
        else if (field=="spread") g.spread=n;
        else if (field=="gain") g.gain=n;
        else if (field=="color") g.color=n;
        else JS_ERROR("unknown native:glow control");
      }
      if (!freej_ops::valid_glow(g)) JS_ERROR("native:glow control out of range");
      if (!g.gain) effect={};
    }
    show_owner(cx).set_effect(layer,effect);
    args.rval().setUndefined();
    return true;
  });
}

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
      !JS_DefineFunction(cx,base,"setNativeEffect",set_native_effect,1,0) ||
      !JS_InitClass(cx, global, &movie_class, base, "MovieLayer", construct_layer<false>, 1,
                 nullptr, nullptr, nullptr, nullptr)) return false;
  JS::RootedObject image(cx, JS_InitClass(cx, global, &image_class, base, "ImageLayer", construct_layer<true>, 1,
                 nullptr, freej_show::image_analysis_methods, nullptr, nullptr));
  return image && JS_DefineFunction(cx,image,"freeze",freeze_image,1,0) &&
    register_artwork(cx, global, base) && register_show_svg(cx, global, base);
}
}
