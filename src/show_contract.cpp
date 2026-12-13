#include "show_contract.h"
#include <frei0r_freej.h>
#include <js/Conversions.h>
#include <js/PropertyAndElement.h>
#include <cmath>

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
bool unary_filter(JSContext *cx,FilterInstance *instance) {
#ifdef WITH_FREI0R
  auto *effect=instance ? dynamic_cast<Freior *>(instance->proto) : nullptr;
  if (effect && effect->info.plugin_type==F0R_PLUGIN_TYPE_FILTER) return true;
#endif
  JS_ReportErrorASCII(cx,"layer.add_filter requires a one-input frei0r Filter"); return false;
}
bool parameter(JSContext *cx,FilterInstance &instance,unsigned argc,const JS::HandleValueArray &argv,bool strict) {
  if (argc<2) { JS_ReportErrorASCII(cx,"set_parameter requires name/index and values"); return false; }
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
}
