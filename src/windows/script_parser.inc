#include "show_host.h"
#include <callbacks_js.h>
#ifdef WITH_LUNASVG
#include "../lunasvg_layer_js.h"
#endif
#include <js/ErrorReport.h>
#include <js/Exception.h>
#include <js/GlobalObject.h>
#include <js/Initialization.h>
#include <js/Interrupt.h>
#include <js/Object.h>
#include <js/Realm.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <vector>

const JSClassOps freej_wrapper_ops = {};

void *js_get_native(JSContext *, JS::Value value, const JSClass *type) {
  if (!value.isObject() || JS::GetClass(&value.toObject()) != type) return nullptr;
  return js_private(&value.toObject());
}
JSObject *js_new_wrapper(JSContext *cx, const JSClass *type) {
  JS::RootedObject global(cx, JS::CurrentGlobalOrNull(cx));
  JS::RootedValue constructor(cx), prototype(cx);
  if (!JS_GetProperty(cx, global, type->name, &constructor) || !constructor.isObject()) return nullptr;
  JS::RootedObject ctor(cx, &constructor.toObject());
  if (!JS_GetProperty(cx, ctor, "prototype", &prototype) || !prototype.isObject()) return nullptr;
  JS::RootedObject proto(cx, &prototype.toObject());
  return JS_NewObjectWithGivenProto(cx, type, proto);
}

namespace freej_windows {
namespace {
struct Execution {
  ShowHost &host;
  bool timeline;
  std::uint32_t random_state = 0;
  freej_show::FrameCallback frame;
  std::vector<std::unique_ptr<JS::PersistentRootedObject>> roots;
  std::vector<std::shared_ptr<FilterInstance>> filters;
  JS::PersistentRootedObject svg_node, svg_text;
};
thread_local Execution *active_execution=nullptr;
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
ShowLayer *layer_object(JSContext *cx, JS::Value value) {
  if (value.isObject()) {
    if (auto *layer = static_cast<ShowLayer *>(js_private(&value.toObject()))) return layer;
  }
  JS_ReportErrorASCII(cx, "expected a live layer");
  return nullptr;
}
JSObject *svg_node_prototype(JSContext *, bool text) {
  return text ? active_execution->svg_text.get() : active_execution->svg_node.get();
}
bool register_show_svg(JSContext *cx, JS::HandleObject global, JS::HandleObject base) {
#ifdef WITH_LUNASVG
  JS::RootedObject node(cx), text(cx);
  if (!register_svg_layer(cx, global, base, &node, &text)) return false;
  active_execution->svg_node.init(cx, node);
  active_execution->svg_text.init(cx, text);
#endif
  return true;
}
std::shared_ptr<FilterInstance> filter_object(JSContext *cx,JS::Value value) {
  if (value.isObject() && std::string(JS::GetClass(&value.toObject())->name)=="Filter") {
    auto *native=JS::GetMaybePtrFromReservedSlot<FilterInstance>(&value.toObject(),0);
    for (const auto &filter : active_execution->filters) if (filter.get()==native) return filter;
  }
  JS_ReportErrorASCII(cx,"expected a live Filter"); return {};
}
bool can_run(JSContext *cx) {
  if (!active_execution->timeline && !active_execution->frame.initialized()) return true;
  JS_ReportErrorASCII(cx, "let FreeJ advance the on_show_frame callback");
  return false;
}

void evaluate_show(ShowHost &host, const std::string &file, bool timeline) {
  std::unique_ptr<JSContext,decltype(&JS_DestroyContext)> owned(freej_show::new_context(),JS_DestroyContext);
  JSContext *cx=owned.get();
  if (!cx) throw std::runtime_error("cannot create pinned JS runtime");
  bool success = false;
  {
    Execution execution{host, timeline}; active_execution=&execution;
    host.interrupt_target(cx);
    struct Unbind {
      ShowHost &host;
      ~Unbind() {host.end_script();host.interrupt_target(nullptr);active_execution=nullptr;}
    } unbind{host};
    JS::RootedObject global(cx);
    if (JS::InitSelfHostedCode(cx) && JS_AddInterruptCallback(cx,interrupt)) {
      global=freej_show::new_global(cx);
      if (global) {
        JSAutoRealm realm(cx,global);
        if (freej_show::init_global(cx, global) && register_context(cx,global) &&
            register_layers(cx,global) && register_filters(cx,global)) {
          std::ifstream input(std::filesystem::u8path(file),std::ios::binary);
          if (!input) throw std::runtime_error("cannot open script: " + file);
          else {
            std::string source{std::istreambuf_iterator<char>(input),{}};
            host.begin_script();
            success = !host.stopped() && freej_show::evaluate(cx, file.c_str(), source);
            if (success && timeline && !execution.frame.initialized())
              throw std::runtime_error("timeline shows require an on_show_frame callback");
            while (success && execution.frame.initialized() && !host.stopped()) {
              success = execution.frame.dispatch(cx);
              if (success && !host.stopped()) {
                host.run(0);
                host.released();
              }
            }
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
          report.init(cx,exception,JS::ErrorReportBuilder::NoSideEffects)) {
        const char *description = report.toStringResult().c_str();
        if (description) {
          const auto *details = report.report();
          const auto location = details && details->lineno
            ? file + ":" + std::to_string(details->lineno) : file;
          throw std::runtime_error(location + ": " + description);
        }
      }
      JS_ClearPendingException(cx);
    }
    if (!success && !(host.stopped() && !exception_pending))
      throw std::runtime_error("cannot evaluate script: " + file);
  }
}
}

freej_show::HostState freej_show::host_state(JSContext *) {
  auto &script = *freej_windows::active_execution;
  return {&script.frame, &script.random_state, script.host.clock()};
}
