#include "show_contract.h"
#include "show_object_bindings.h"
#include "image_analysis_js.h"
#include <callbacks_js.h>
#include <frei0r_freej.h>
#include <js/Conversions.h>
#include <js/Array.h>
#include <jsfriendapi.h>
#include <js/PropertyAndElement.h>
#ifdef FREEJ_WINDOWS_SHOW_HOST
#include "engine/filter_chain.h"
#endif
#include <cmath>
#include <exception>
#include <new>

namespace freej_show {
bool placement(JSContext *cx,unsigned argc,const JS::HandleValueArray &argv,Placement &out) {
  if (!argc) { JS_ReportErrorASCII(cx,"place requires a layout box or null"); return false; }
  if (argv[0].isNull()) return true;
  if (!argv[0].isObject()) { JS_ReportErrorASCII(cx,"expected a layout box or null"); return false; }
  JS::RootedObject object(cx,&argv[0].toObject());
  auto read=[&](const char *key,double &v) {
    JS::RootedValue value(cx); return JS_GetProperty(cx,object,key,&value) && js_get_double(cx,value,v);
  };
  double x,y,w,h,opacity=1;
  if (!read("x",x)||!read("y",y)||!read("width",w)||!read("height",h)) return false;
  if (std::abs(x)>16777216 || std::abs(y)>16777216 || w<0 || h<0 || w>4096 || h>4096) {
    JS_ReportErrorASCII(cx,"layout box is outside supported pixel bounds"); return false;
  }
  JS::RootedValue alpha(cx);
  if (!JS_GetProperty(cx,object,"opacity",&alpha) || (!alpha.isUndefined() && !js_get_double(cx,alpha,opacity))) return false;
  if (opacity<0 || opacity>1) { JS_ReportErrorASCII(cx,"opacity must be between 0 and 1"); return false; }
  const int left=std::lround(x),top=std::lround(y);
  out.box=SDL_Rect{left,top,int(std::lround(x+w))-left,int(std::lround(y+h))-top};
  out.opacity=Uint8(std::lround(opacity*255));
  if (argc>1) {
    std::string fit;
    if (!js_get_string(cx,argv[1],fit)) return false;
    if (fit=="cover") out.fit=LayoutFit::cover;
    else if(fit=="stretch") out.fit=LayoutFit::stretch;
    else if(fit!="contain") { JS_ReportErrorASCII(cx,"fit must be contain, cover or stretch"); return false; }
  }
  return true;
}
bool duration(JSContext *cx,unsigned argc,const JS::HandleValueArray &argv,double &seconds) {
  seconds=0;
  if (argc && !js_get_double(cx,argv[0],seconds)) return false;
  return true;
}
bool unary_filter(JSContext *cx, FilterInstance &instance, bool require_frei0r) {
#ifdef FREEJ_WINDOWS_SHOW_HOST
  if (dynamic_cast<freej_engine::NativeFilter *>(&instance)) return true;
#endif
#ifdef WITH_FREI0R
  auto *effect = dynamic_cast<Freior *>(instance.proto);
  if (effect && effect->info.plugin_type == F0R_PLUGIN_TYPE_FILTER)
    return true;
  if (!effect && !require_frei0r)
    return true;
#else
  if (!require_frei0r)
    return true;
#endif
  JS_ReportErrorASCII(cx,"layer.add_filter requires a one-input frei0r Filter"); return false;
}
bool parameter(JSContext *cx,FilterInstance &instance,unsigned argc,const JS::HandleValueArray &argv,bool strict) {
  if (argc<2) { JS_ReportErrorASCII(cx,"set_parameter requires name/index and values"); return false; }
#ifdef FREEJ_WINDOWS_SHOW_HOST
  if (auto *native=dynamic_cast<freej_engine::NativeFilter *>(&instance)) {
    if (native->effect.operation!=freej_ops::Operation::glow || argc!=2 || !argv[1].isNumber()) {
      JS_ReportErrorASCII(cx,"expected a glow parameter and integer value"); return false;
    }
    const double value=argv[1].toNumber();
    if (!(value>=0 && value<=0xffffff && value==std::floor(value))) {
      JS_ReportErrorASCII(cx,"expected integer glow control"); return false;
    }
    auto glow=native->effect.glow;
    std::string name;
    if (!argv[0].isNumber() && !js_get_string(cx,argv[0],name)) return false;
    SDL_strlwr(name.data());
    const double index=argv[0].isNumber()?argv[0].toNumber():0;
    if (name=="radius" || index==1) glow.radius=value;
    else if (name=="threshold" || index==2) glow.threshold=value;
    else if (name=="spread" || index==3) glow.spread=value;
    else if (name=="gain" || index==4) glow.gain=value;
    else if (name=="color" || index==5) glow.color=value;
    else { JS_ReportErrorASCII(cx,"unknown glow control"); return false; }
    if (!freej_ops::valid_glow(glow)) {
      JS_ReportErrorASCII(cx,"glow control out of range"); return false;
    }
    native->effect.glow=glow;
    return true;
  }
#endif
  std::lock_guard<Linklist<Parameter>> lock(instance.parameters);
  int32_t index=0;
  Parameter *parameter=nullptr;
  if (argv[0].isNumber()) {
    if (!js_get_int(cx,argv[0],index)) return false;
    parameter=instance.parameters.pick(index);
  } else {
    std::string name;
    if (!js_get_string(cx,argv[0],name)) return false;
    parameter=instance.parameters.search(name.c_str(),&index);
  }
  if (!parameter) {
    if (strict) JS_ReportErrorASCII(cx,"filter parameter not found");
    else error("filter parameter not found");
    return !strict;
  }
  if (parameter->type==Parameter::STRING) {
    std::string text;
    return js_get_string(cx,argv[1],text) && instance.set_parameter_value(index,text.data());
  }
  double values[3]{};
  const unsigned count=parameter->type==Parameter::COLOR ? 3 : parameter->type==Parameter::POSITION ? 2 : 1;
  if (argc<count+1) { JS_ReportErrorASCII(cx,"not enough filter parameter components"); return false; }
  for (unsigned n=0;n<count;++n)
    if (!JS::ToNumber(cx,argv[n+1],&values[n])) return false;
  bool ok;
  if (parameter->type==Parameter::BOOL) {
    bool enabled=values[0]!=0;
    ok=(!strict || std::isfinite(values[0])) && instance.set_parameter_value(index,&enabled);
  } else ok=instance.set_parameter_value(index,values);
  if (!ok) {
    if(strict) JS_ReportErrorASCII(cx,"filter parameter value is outside its supported range");
    else error("filter parameter value is outside its supported range");
  }
  return ok || !strict;
}

namespace {
using object_host::LayerAction;
using object_host::Receiver;

constexpr bool strict_objects() {
  return object_host::compatibility == object_host::Compatibility::strict;
}

template<LayerAction Action>
bool activity(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  auto *layer = object_host::layer(cx, args.thisv(), Receiver::method);
  if (!layer || !object_host::change_activity(cx, *layer, Action))
    return false;
  args.rval().setUndefined();
  return true;
}

bool layer_position(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  auto *layer = object_host::layer(cx, args.thisv(), Receiver::method);
  if (!layer)
    return false;
  const bool strict = strict_objects();
  if (!strict && argc < 2) {
    JS_ReportErrorUTF8(cx, "in function 'layer_set_position': 'missing argument'");
    return false;
  }
  const auto coordinate = [&](JS::HandleValue value, int32_t &out) {
    if (!strict && (value.isString() || value.isBoolean())) {
      error("position arguments must be numeric");
      out = 0;
      return true;
    }
    return js_get_int(cx, value, out);
  };
  int32_t x, y;
  if ((strict && argc != 2) || !coordinate(args[0], x) || !coordinate(args[1], y) ||
      (strict && (x < -16777216 || x > 16777216 || y < -16777216 || y > 16777216))) {
    if (strict)
      JS_ReportErrorUTF8(cx, "in function 'operator()': 'set_position requires two pixel coordinates'");
    return false;
  }
  if (!object_host::move(cx, *layer, x, y))
    return false;
  args.rval().setUndefined();
  return true;
}

bool layer_placement(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  if (!object_host::layer(cx, args.thisv(), Receiver::method))
    return false;
  Placement value;
  if (!placement(cx, argc, args, value))
    return false;
  // Layout getters can run script. Resolve the receiver again before using it.
  auto *layer = object_host::layer(cx, args.thisv(), Receiver::method);
  if (!layer || !object_host::place(cx, *layer, value))
    return false;
  args.rval().setUndefined();
  return true;
}

bool layer_blit(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  auto *layer = object_host::layer(cx, args.thisv(), Receiver::method);
  if (!layer)
    return false;
  if (!argc) {
    if (!strict_objects())
      JS_ReportErrorASCII(cx, "layer_set_blit requires at least 1 arguments");
    return false;
  }
  std::string operation;
  if (!js_get_string(cx, args[0], operation) || !object_host::blit(cx, *layer, operation))
    return false;
  args.rval().setUndefined();
  return true;
}

bool layer_filter(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  auto *layer = object_host::layer(cx, args.thisv(), Receiver::method);
  if (!layer)
    return false;
  const bool strict = strict_objects();
  if (!argc) {
    JS_ReportErrorASCII(cx, "%s", strict ? "add_filter requires a Filter"
                                        : "layer_add_filter requires at least 1 arguments");
    return false;
  }
  const auto filter = object_host::filter(cx, args[0], false);
  if (!filter || !unary_filter(cx, *filter, strict) || !object_host::attach_filter(cx, *layer, filter))
    return false;
  args.rval().setUndefined();
  return true;
}

template<bool Height>
bool layer_dimension(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  auto *layer = object_host::layer(cx, args.thisv(), Receiver::property);
  int value;
  if (!layer || !object_host::dimension(cx, *layer, Height, value))
    return false;
  args.rval().setInt32(value);
  return true;
}

bool image_analysis(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  freej_image::Image image;
  if (!object_host::image_snapshot(cx, args.thisv(), image))
    return false;
  try {
    return freej_image::describe(cx, image, argc, args, args.rval());
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
  } catch (const std::exception &e) {
    JS_ReportErrorUTF8(cx, "%s", e.what());
  }
  return false;
}

bool filter_parameter(JSContext *cx, unsigned argc, JS::Value *vp) {
  auto args = JS::CallArgsFromVp(argc, vp);
  const auto filter = object_host::filter(cx, args.thisv(), true);
  try {
    if (!filter || !parameter(cx, *filter, argc, args, strict_objects()))
      return false;
    args.rval().setUndefined();
    return true;
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
  } catch (const std::exception &e) {
    JS_ReportErrorUTF8(cx, "%s", e.what());
  }
  return false;
}
}

bool register_layer_members(JSContext *cx, JS::HandleObject prototype) {
  static const JSFunctionSpec methods[] = {
    JS_FN("activate", activity<LayerAction::activate>, 0, 0),
    JS_FN("deactivate", activity<LayerAction::deactivate>, 0, 0),
    JS_FN("start", activity<LayerAction::start>, 0, 0),
    JS_FN("stop", activity<LayerAction::stop>, 0, 0),
    JS_FN("set_blit", layer_blit, 1, 0),
    JS_FN("set_position", layer_position, 2, 0),
    JS_FN("add_filter", layer_filter, 1, 0),
    JS_FN("place", layer_placement, 1, 0),
    JS_FS_END
  };
  static constexpr auto flags = JSPROP_ENUMERATE | (strict_objects() ? 0 : JSPROP_PERMANENT);
  static const JSPropertySpec properties[] = {
    JS_PSG("w", layer_dimension<false>, flags),
    JS_PSG("h", layer_dimension<true>, flags),
    JS_PS_END
  };
  return JS_DefineFunctions(cx, prototype, methods) && JS_DefineProperties(cx, prototype, properties);
}

const JSFunctionSpec image_analysis_methods[] = {
  JS_FN("analyze", image_analysis, 0, 0),
  JS_FS_END
};

const JSFunctionSpec *filter_parameter_methods() {
  static const JSFunctionSpec methods[] = {
    JS_FN("set_parameter", filter_parameter, (strict_objects() ? 2 : 4), 0),
    JS_FS_END
  };
  return methods;
}

/// Apply named controls before publishing a new filter to the script.
bool filter_options(JSContext *cx,FilterInstance &filter,unsigned argc,const JS::HandleValueArray &argv) {
  if (argc<2) return true;
  if (argc>2) {
    JS_ReportErrorASCII(cx,"expected Filter(name) or Filter(name, options)"); return false;
  }
  JS::RootedValue options(cx,argv[1]);
  JS::RootedObject prototype(cx);
  if (!JS_GetClassPrototype(cx,JSProto_Object,&prototype)) return false;
  if (!options.isObject() || !prototype || JS::GetClass(&options.toObject())!=JS::GetClass(prototype)) {
    JS_ReportErrorASCII(cx,"expected a filter parameter dictionary"); return false;
  }
  JS::RootedObject object(cx,&options.toObject());
  JS::RootedIdVector keys(cx);
  if (!js::GetPropertyKeys(cx,object,JSITER_OWNONLY | JSITER_SYMBOLS,&keys)) return false;
  for (auto key : keys) {
    JS::RootedId id(cx,key);
    JS::RootedValueArray<4> args(cx);
    JS::RootedValue value(cx);
    if (!JS_IdToValue(cx,id,args[0]) || !JS_GetPropertyById(cx,object,id,&value)) return false;
    bool array=false;
    if (!JS::IsArrayObject(cx,value,&array)) return false;
    uint32_t count=1;
    if (array) {
      JS::RootedObject components(cx,&value.toObject());
      if (!JS::GetArrayLength(cx,components,&count)) return false;
      if (count<2 || count>3) {
        JS_ReportErrorASCII(cx,"expected two position or three color components"); return false;
      }
      for (uint32_t i=0;i<count;++i)
        if (!JS_GetElement(cx,components,i,args[i+1])) return false;
    } else args[1].set(value);
    if (!parameter(cx,filter,count+1,args,true)) return false;
  }
  return true;
}

bool read_filter_registration(JSContext *cx, unsigned argc, const JS::HandleValueArray &argv, std::string &id) {
  if (argc) {
    if (!js_get_string(cx,argv[0],id)) return false;
    // Keep the plugin spelling for exact matches and diagnostics.
    const auto colon=id.find(':');
    if (colon!=std::string::npos)
      for (size_t i=0;i<colon;++i) id[i]=SDL_tolower(static_cast<unsigned char>(id[i]));
    return true;
  }
  JS_ReportErrorUTF8(cx, "%s", strict_objects() ? "Filter requires a registration ID"
                                               : "in function 'filter_constructor': 'missing argument'");
  return false;
}
}
