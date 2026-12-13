#include "show_host.h"
#include <js/Object.h>
#include <js/PropertyAndElement.h>
#include <js/PropertySpec.h>
namespace freej_windows {
namespace {
const JSClass filter_class={"Filter",JSCLASS_HAS_RESERVED_SLOTS(1)};
bool construct_filter(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp);
  return script_call(cx,[&] {
    if (!argc) { JS_ReportErrorASCII(cx,"Filter requires a registration ID"); return false; }
    std::string id; if (!js_get_string(cx,args[0],id)) return false;
    auto filter=show_owner(cx).filter(id);
    JS::RootedObject object(cx,JS_NewObjectForConstructor(cx,&filter_class,args));
    if (!object) return false;
    root_filter(cx,object,std::move(filter)); args.rval().setObject(*object); return true;
  });
}
bool parameter_binding(JSContext *cx,unsigned argc,JS::Value *vp) {
  auto args=JS::CallArgsFromVp(argc,vp);
  return script_call(cx,[&] {
    auto filter=filter_object(cx,args.thisv()); if (!filter) return false;
    bool result=freej_show::parameter(cx,*filter,argc,args); args.rval().setUndefined(); return result;
  });
}
}
bool register_filters(JSContext *cx,JS::HandleObject global) {
  static const JSFunctionSpec methods[]={JS_FN("set_parameter",parameter_binding,2,0),JS_FS_END};
  return JS_InitClass(cx,global,&filter_class,nullptr,"Filter",construct_filter,1,nullptr,methods,nullptr,nullptr);
}
}
