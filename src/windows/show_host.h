#pragma once
#include "../show_contract.h"
#include "../show_script.h"
#include <image_analysis.h>
#include "../show_export.h"
#include "../engine/live_pacing.h"
#include "../engine/live_effect.h"
#include "../engine/frame_storage.h"
#include <functional>
#include <exception>
#include <memory>
#include <new>
#include <string>

namespace freej_windows {
using freej_engine::LiveStep;
using freej_engine::LivePacing;
using freej_show::ShowExport;
using freej_show::ShowWriter;
struct ShowCancelled : std::exception {
  const char *what() const noexcept override { return "show cancelled by window close"; }
};
struct ShowLayer;
class Drawing;
class SvgArtwork;
enum class Artwork { geometry, vector, text, generator, svg };
class ShowHost {
public:
  explicit ShowHost(LivePacing = LivePacing::deadline);
  ~ShowHost();
  ShowHost(const ShowHost &)=delete;
  using FrameSink = std::function<bool(const freej_engine::FrameLease &, int)>;
  using TimelineSink = std::function<bool(SDL_Surface &, int)>;
  // The caller owns SpiderMonkey initialization and shutdown across shows.
  void execute(const std::string &file, const ShowExport *output, const std::filesystem::path &record,
               FrameSink sink = {});
  // A timeline worker owns both the realm and its offscreen canvas.
  void timeline(const std::string &file, const ShowExport &output, TimelineSink sink);
  freej_show::Clock clock() const;
  ShowLayer *load(bool image,const std::string &file);
  /// Evaluate the image filter chain once and own a detached still.
  ShowLayer *freeze(ShowLayer *, double seconds);
  freej_image::Image snapshot(ShowLayer *);
  ShowLayer *create(Artwork, int width, int height, const std::string &registration = {});
  Drawing &drawing(ShowLayer *);
#ifdef WITH_LUNASVG
  SvgArtwork &svg(ShowLayer *);
#endif
  std::shared_ptr<FilterInstance> generator(ShowLayer *);
  void set_fps(double);
  void set_clear(bool);
  void attach(ShowLayer *);
  void start(ShowLayer *,bool active=true);
  int dimension(ShowLayer *,bool height);
  int canvas_dimension(bool height);
  void move(ShowLayer *, int x, int y);
  void place(ShowLayer *,const freej_show::Placement &);
  void blit(ShowLayer *,const std::string &);
  void set_effect(ShowLayer *,freej_engine::LiveEffect);
  void add_filter(ShowLayer *,const std::shared_ptr<FilterInstance> &);
  std::shared_ptr<FilterInstance> filter(const std::string &);
  void run(double seconds);
  /// Anchor live pacing on the JS worker immediately before evaluation.
  void begin_script();
  /// Discard pacing state when evaluation ends, including an uncaught error.
  void end_script();
  /// Mark the actual run-binding release to JS; indexed export bypasses pacing.
  void released();
  void quit();
  bool stopped() const;
  void interrupt_target(JSContext *);
private:
  struct State;
  std::unique_ptr<State> state_;
};
int show(const std::string &file, const ShowExport *output = nullptr, LivePacing = LivePacing::deadline,
         const std::filesystem::path &record = {});
// JS runs on one worker. SDL and native mutations are marshalled to the main
// event thread, which continues receiving close events during busy JavaScript.
void evaluate_show(ShowHost &, const std::string &file, bool timeline = false);
bool can_run(JSContext *);
ShowHost &show_owner(JSContext *);
bool register_context(JSContext *,JS::HandleObject);
bool register_layers(JSContext *,JS::HandleObject);
bool register_artwork(JSContext *, JS::HandleObject, JS::HandleObject);
JSObject *svg_node_prototype(JSContext *, bool);
bool register_show_svg(JSContext *, JS::HandleObject, JS::HandleObject);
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
