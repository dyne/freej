#pragma once
#include "frame_storage.h"
#include "picture_owner.h"
#include <algorithm>
#include <stdexcept>
class ViewPort;
namespace freej_engine {
// Private executable/library bridge. Installed SDK layouts and vtables do not
// depend on it. Registration precedes Context creation; the table has static
// process lifetime and is never replaced while a viewport exists.
enum class LiveViewportOp { attach, detach, clear, compose, present, composed, snapshot, expose, resize, check, presented_cpu, failure, picture_graph };
struct LiveComposeV1 {
  FrameLease picture;
  std::chrono::nanoseconds timestamp{};
};
struct
#if defined(__GNUC__)
__attribute__((visibility("hidden")))
#endif
LiveAttachV1 {void *window=nullptr;std::shared_ptr<PictureScreenState> picture;};
struct LiveSnapshotV1 { FrameLease frame; };
struct LiveViewportHooksV1 {
  bool (*call)(ViewPort&,LiveViewportOp,void*);
};
void register_live_viewport_v1(const LiveViewportHooksV1*);
#if defined(__GNUC__)
__attribute__((visibility("hidden")))
#endif
const LiveViewportHooksV1 *live_viewport_hooks();
#if defined(__GNUC__)
__attribute__((visibility("hidden")))
#endif
bool live_viewport_attached(const ViewPort&);
#if defined(__GNUC__)
__attribute__((visibility("hidden")))
#endif
void mark_live_viewport(const ViewPort&,bool);
struct
#if defined(__GNUC__)
__attribute__((visibility("hidden")))
#endif
LiveCpuEntry {const ViewPort *screen;};
#if defined(__GNUC__)
__attribute__((visibility("hidden")))
#endif
inline thread_local std::vector<LiveCpuEntry> live_cpu_access;
struct
#if defined(__GNUC__)
__attribute__((visibility("hidden")))
#endif
LiveCpuAccess {
  const ViewPort &screen;
  explicit LiveCpuAccess(const ViewPort &value):screen(value){enter(screen);}
  ~LiveCpuAccess(){leave(screen);}
  static void enter(const ViewPort &screen){if(live_viewport_hooks())live_cpu_access.push_back({&screen});}
  static void leave(const ViewPort &screen){
    if(!live_viewport_hooks())return;
    auto it=std::find_if(live_cpu_access.rbegin(),live_cpu_access.rend(),[&](auto entry){return entry.screen==&screen;});
    if(it!=live_cpu_access.rend())live_cpu_access.erase(std::next(it).base());
  }
  static bool needs_expose(const ViewPort &screen){
    if(!live_viewport_attached(screen) || std::find_if(live_cpu_access.begin(),live_cpu_access.end(),[&](auto entry){return entry.screen==&screen;})!=live_cpu_access.end())return false;
    if(!live_cpu_access.empty())throw std::logic_error("GPU observation while another viewport surface is locked");
    return true;
  }
};
inline bool live_viewport(ViewPort &screen,LiveViewportOp op,void *arg=nullptr) {
  const auto *hooks=live_viewport_hooks();
  if(!hooks || (op!=LiveViewportOp::attach && !live_viewport_attached(screen)))return false;
  if(hooks && !live_cpu_access.empty() &&
     (op==LiveViewportOp::snapshot || op==LiveViewportOp::compose || op==LiveViewportOp::present ||
      op==LiveViewportOp::picture_graph))
    throw std::logic_error("GPU operation while a viewport surface is locked");
  const bool handled=hooks->call(screen,op,arg);
  if(handled && op==LiveViewportOp::attach)mark_live_viewport(screen,true);
  if(op==LiveViewportOp::detach)mark_live_viewport(screen,false);
  return handled;
}
}
