#include "show_host.h"
#include <js/CompilationAndEvaluation.h>
#include <js/CompileOptions.h>
#include <js/ErrorReport.h>
#include <js/Exception.h>
#include <js/GlobalObject.h>
#include <js/Initialization.h>
#include <js/Interrupt.h>
#include <js/Object.h>
#include <js/Realm.h>
#include <js/SourceText.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

namespace freej_windows {
namespace {
struct Execution {
  ShowHost &host;
  std::vector<std::unique_ptr<JS::PersistentRootedObject>> roots;
  std::vector<std::shared_ptr<FilterInstance>> filters;
};
thread_local Execution *active_execution=nullptr;
const JSClass global_class={"FreeJ",JSCLASS_GLOBAL_FLAGS,&JS::DefaultGlobalClassOps};
bool interrupt(JSContext *) { return active_execution && !active_execution->host.stopped(); }
}
ShowHost &show_owner(JSContext *) { return active_execution->host; }
void root_object(JSContext *cx,JS::HandleObject object) {
  active_execution->roots.push_back(std::make_unique<JS::PersistentRootedObject>(cx,object));
}
void root_filter(JSContext *cx,JS::HandleObject object,std::shared_ptr<FilterInstance> filter) {
  JS::SetReservedSlot(object,0,JS::PrivateValue(filter.get()));
  active_execution->filters.push_back(std::move(filter));
  root_object(cx,object);
}
ShowLayer *layer_object(JSContext *cx,JS::Value value) {
  if (value.isObject()) {
    const auto *clasp=JS::GetClass(&value.toObject());
    if (std::string(clasp->name)=="MovieLayer" || std::string(clasp->name)=="ImageLayer")
      return JS::GetMaybePtrFromReservedSlot<ShowLayer>(&value.toObject(),0);
  }
  JS_ReportErrorASCII(cx,"expected a live MovieLayer or ImageLayer"); return nullptr;
}
std::shared_ptr<FilterInstance> filter_object(JSContext *cx,JS::Value value) {
  if (value.isObject() && std::string(JS::GetClass(&value.toObject())->name)=="Filter") {
    auto *native=JS::GetMaybePtrFromReservedSlot<FilterInstance>(&value.toObject(),0);
    for (const auto &filter : active_execution->filters) if (filter.get()==native) return filter;
  }
  JS_ReportErrorASCII(cx,"expected a live Filter"); return {};
}
int evaluate_show(ShowHost &host,const std::string &file) {
  std::unique_ptr<JSContext,decltype(&JS_DestroyContext)> owned(JS_NewContext(32*1024*1024),JS_DestroyContext);
  JSContext *cx=owned.get();
  if (!cx) { std::cerr << "freej: cannot create pinned JS runtime\n"; return 1; }
  int result=1;
  {
    Execution execution{host}; active_execution=&execution;
    host.interrupt_target(cx);
    struct Unbind {
      ShowHost &host;
      ~Unbind() {host.interrupt_target(nullptr);active_execution=nullptr;}
    } unbind{host};
    JS::RootedObject global(cx);
    if (JS::InitSelfHostedCode(cx) && JS_AddInterruptCallback(cx,interrupt)) {
      JS::RealmOptions options;
      global=JS_NewGlobalObject(cx,&global_class,nullptr,JS::FireOnNewGlobalHook,options);
      if (global) {
        JSAutoRealm realm(cx,global);
        if (JS::InitRealmStandardClasses(cx) && register_context(cx,global) &&
            register_layers(cx,global) && register_filters(cx,global)) {
          std::ifstream input(std::filesystem::u8path(file),std::ios::binary);
          if (!input) std::cerr << "freej: cannot open script: " << file << '\n';
          else {
            std::string source{std::istreambuf_iterator<char>(input),{}};
            JS::CompileOptions compile(cx); compile.setFileAndLine(file.c_str(),1);
            JS::SourceText<mozilla::Utf8Unit> text;
            JS::RootedValue value(cx);
            if (text.init(cx,source.data(),source.size(),JS::SourceOwnership::Borrowed) &&
                JS::Evaluate(cx,compile,text,&value)) result=0;
          }
        }
      }
    }
    const bool exception_pending=JS_IsExceptionPending(cx);
    if (exception_pending && global) {
      JSAutoRealm reporting_realm(cx,global);
      JS::ExceptionStack exception(cx);
      JS::ErrorReportBuilder report(cx);
      if (JS::StealPendingExceptionStack(cx,&exception) &&
          report.init(cx,exception,JS::ErrorReportBuilder::NoSideEffects)) JS::PrintError(stderr,report,false);
      JS_ClearPendingException(cx);
    }
    if (host.stopped() && !exception_pending) result=0;
  }
  return result;
}
}
