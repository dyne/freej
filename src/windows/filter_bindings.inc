#include "show_host.h"
#include <js/Object.h>
#include <js/PropertyAndElement.h>
#include <js/PropertySpec.h>

freej_show::object_host::FilterReference freej_show::object_host::filter(
    JSContext *cx, JS::HandleValue value, bool) {
  FilterReference result;
  freej_windows::script_call(cx, [&] {
    result = freej_windows::filter_object(cx, value);
    return bool(result);
  });
  return result;
}

namespace freej_windows {
namespace {
const JSClass filter_class={"Filter",JSCLASS_HAS_RESERVED_SLOTS(1)};
bool construct_filter(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp);
  return script_call(cx,[&] {
    std::string id;
    if (!freej_show::read_filter_registration(cx, argc, args, id))
      return false;
    auto filter=show_owner(cx).filter(id);
    if (!freej_show::filter_options(cx,*filter,argc,args)) return false;
    JS::RootedObject object(cx,JS_NewObjectForConstructor(cx,&filter_class,args));
    if (!object) return false;
    root_filter(cx,object,std::move(filter)); args.rval().setObject(*object); return true;
  });
}
}
bool register_filters(JSContext *cx,JS::HandleObject global) {
  return JS_InitClass(cx, global, &filter_class, nullptr, "Filter", construct_filter, 1,
                      nullptr, freej_show::filter_parameter_methods(), nullptr, nullptr);
}
}
