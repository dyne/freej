#pragma once
#include "device_owner.h"
#include "placement.h"
#include "resources.h"
#include <memory>

namespace freej_gpu {
struct CanvasInput {
  unsigned width=0,height=0;
  bool clear=false; // Context's ordinary default is no clear.
  bool linear_placement=false;
  bool opaque_clear=false; // The standalone show mixer clears to opaque black.
  bool presentation_seed=false; // Re-upload an already committed CPU canvas, preserving Picture state.
  std::chrono::nanoseconds timestamp{};
  std::vector<FrozenDraw> draws;
  freej_engine::FrameLease picture; // Optional raw whole-canvas override.
};
struct HistoryCosts {
  std::uint64_t gpu_commits=0,cpu_commits=0,aborts=0,warnings=0,resets=0;
  std::uint64_t upload_bytes=0,download_bytes=0,canvas_copy_bytes=0;
  std::uint64_t submit_record_ns=0,download_ns=0;
  std::uint64_t gpu_draws=0,upload_calls=0,upload_cache_hits=0;
};
// Native owner only. DeviceOwner outlives this canvas. No SDL handle is retained;
// tokens and immutable CPU frames are the only state crossing operations.
class HistoryCanvas final {
public:
  using Warn=std::function<void(const char*)>;
  HistoryCanvas(DeviceOwner&,std::uint64_t output,Warn warning);
  ~HistoryCanvas();
  HistoryCanvas(const HistoryCanvas&)=delete;
  HistoryCanvas& operator=(const HistoryCanvas&)=delete;
  bool begin(const CanvasInput&); // Whole-frame preflight, then reserve pending.
  bool submit(); // Publish only after successful native submission.
  bool abort();
  bool lost(std::uint64_t epoch); // Only after that owner's generation is lost.
  // Forced captures may retain an observation, but never seed recovery.
  freej_engine::FrameLease capture(bool retain_snapshot=false,bool force_gpu=false);
  freej_engine::FrameLease cpu_base(const CanvasInput&); // Exactly one materialization per revision.
  freej_engine::FrameLease retained_cpu() const; // Known CPU bytes only; never initiates a readback.
  bool commit_cpu(freej_engine::FrameLease,bool picture_presented=false);
  bool commit_picture(FrameToken source,FrameToken reserved,unsigned,unsigned,std::chrono::nanoseconds);
  bool commit_picture(GraphTextureInput source,FrameToken reserved,unsigned,unsigned,std::chrono::nanoseconds);
  void close();
  FrameToken committed() const { return committed_; }
  std::uint64_t revision() const { return revision_; }
  std::chrono::nanoseconds timestamp() const { return timestamp_; }
  unsigned width() const { return width_; }
  unsigned height() const { return height_; }
  bool picture_presented() const { return picture_; }
  const char *reason() const { return reason_; }
  const HistoryCosts &costs() const { return costs_; }
private:
  struct Pending;
  bool blank_for(const CanvasInput&,bool picture) const;
  bool valid(const freej_engine::FrameLease&) const;
  FrozenDraw image(const freej_engine::FrameLease&,std::uint64_t epoch) const;
  freej_engine::FrameLease cpu_frame(const std::vector<std::uint32_t>&,unsigned,unsigned,std::chrono::nanoseconds);
  DeviceOwner &owner_;
  const std::uint64_t output_;
  Warn warning_;
  std::unique_ptr<Pending> pending_;
  FrameToken committed_;
  std::uint64_t revision_=0,epoch_=0,cpu_revision_=0,lost_epoch_=0,pool_epoch_=0;
  unsigned width_=0,height_=0;
  bool picture_=false,reset_=false,closed_=false;
  std::chrono::nanoseconds timestamp_{};
  freej_engine::FrameLease cpu_;
  freej_engine::FrameLease gpu_observation_;
  freej_engine::FrameStore snapshots_;
  const char *reason_="none";
  HistoryCosts costs_;
};
}
