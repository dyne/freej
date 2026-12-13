#pragma once
#include "../show_contract.h"
#include <functional>
#include <exception>
#include <memory>
#include <new>
#include <string>

namespace freej_windows {
struct ShowCancelled : std::exception {
  const char *what() const noexcept override { return "show cancelled by window close"; }
};
struct ShowLayer;
class ShowHost {
public:
  ShowHost();
  ~ShowHost();
  ShowHost(const ShowHost &)=delete;
  int execute(const std::string &file);
  ShowLayer *load(bool image,const std::string &file);
  void attach(ShowLayer *);
  void start(ShowLayer *,bool active=true);
  int dimension(ShowLayer *,bool height);
  void place(ShowLayer *,const freej_show::Placement &);
  void blit(ShowLayer *,const std::string &);
  void add_filter(ShowLayer *,const std::shared_ptr<FilterInstance> &);
  std::shared_ptr<FilterInstance> filter(const std::string &);
  void run(double seconds);
  void quit();
  bool stopped() const;
  void interrupt_target(JSContext *);
private:
  struct State;
  std::unique_ptr<State> state_;
};
int show(const std::string &file);
// JS runs on one worker. SDL and native mutations are marshalled to the main
// event thread, which continues receiving close events during busy JavaScript.
int evaluate_show(ShowHost &,const std::string &file);
ShowHost &show_owner(JSContext *);
bool register_context(JSContext *,JS::HandleObject);
bool register_layers(JSContext *,JS::HandleObject);
bool register_filters(JSContext *,JS::HandleObject);
void root_object(JSContext *,JS::HandleObject);
void root_filter(JSContext *,JS::HandleObject,std::shared_ptr<FilterInstance>);
template<class Work> bool script_call(JSContext *cx,Work work) {
  try { return work(); }
  catch (const ShowCancelled &) { return false; }
  catch (const std::bad_alloc &) { JS_ReportOutOfMemory(cx); return false; }
  catch (const std::exception &e) { JS_ReportErrorUTF8(cx,"%s",e.what()); return false; }
}
ShowLayer *layer_object(JSContext *,JS::Value);
std::shared_ptr<FilterInstance> filter_object(JSContext *,JS::Value);
}
