#pragma once
#include "history.h"
class ViewPort;
namespace freej_gpu {
// Register once before Contexts are constructed. Lifetime is the executable's.
void enable_live(Mode mode=Mode::vulkan);
// Production automatic registration requires shipped qualification data.
void enable_qualified_live(const Observation&);
bool live_failed();
// Native-only, with a live attached viewport and no engine/list/surface locks.
// Consumers may supply a cloned immutable whole-canvas lease. The caller keeps
// the viewport alive through this synchronous operation; no borrowed frame data.
bool compose_live_picture(ViewPort&,freej_engine::FrameLease,std::chrono::nanoseconds);
// Native test observations of the logical canvas; never a swapchain read.
freej_engine::FrameLease capture_live(ViewPort&);
struct LiveStats { std::uint64_t presents=0,deferred=0; HistoryCosts costs; std::uint64_t cpu_composites=0;
  std::uint64_t frames=0,presented_frame=0,transitions=0;bool cpu_device=false;std::string reason,fatal;
  std::uint64_t device_epoch=0,output_identity=0,committed_serial=0,held_signals=0;
  std::uint64_t upload_record_ns=0,upload_calls=0,upload_cache_hits=0; };
LiveStats live_stats(ViewPort&);
#ifdef FREEJ_GPU_TESTING
void defer_live_for_test(ViewPort&,int);
void stamp_live_for_test(ViewPort&,std::chrono::nanoseconds);
enum class LiveFault {none,claim,allocation,submit,present,loss,present_loss,present_readback,pressure,budget,
  encode_exception,present_exception,snapshot_wait,snapshot_exception,base_wait,base_exception,graph_submit,graph_admission,graph_trace,graph_commit,graph_upload_budget,graph_reservation};
void enable_auto_live_for_test();
void fault_live_for_test(ViewPort&,LiveFault);
void claim_fault_for_test();
void after_freeze_for_test(ViewPort&,std::function<void()>);
bool crossed_live_present_for_test(ViewPort&,ViewPort&);
void hold_live_output_for_test(ViewPort&,bool);
ResourceStats live_resources_for_test(ViewPort&,bool drain);
#endif
}
