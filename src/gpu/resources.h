#pragma once
#include "upload.h"
#include <array>
#include <functional>
#include <map>
#include <set>

namespace freej_gpu {
class Nv12Converter;
struct FrameToken {
  std::uint64_t epoch=0, output=0, serial=0;
  explicit operator bool() const { return serial!=0; }
};
struct FrameAdmission { FrameToken token; const char *reason="none"; };
struct GraphTextureInput {FrameToken resident;FrozenDraw cpu;unsigned prepared=0;};

// DeviceOwner owns this entire graph. Methods run only inside admitted native
// operations; returned tokens carry identities, never borrowed handles.
class ResourcePool final {
public:
  ResourcePool(SDL_GPUDevice*,std::uint64_t,ResourceStats&,std::function<void()> lost,std::function<bool()> alive);
  ~ResourcePool();
  enum class Target { transient, history, editor };
  FrameAdmission begin(std::uint64_t output,unsigned width,unsigned height,bool download,
                       const std::vector<FrozenDraw>& sources,bool scratch=false,unsigned slots=2,
                       Target kind=Target::transient,bool prefer_nv12=false);
  using Encode=std::function<void(SDL_GPUCommandBuffer*,SDL_GPUTexture*,const std::vector<SDL_GPUTexture*>&)>;
  bool submit(FrameToken,const Encode&);
  using CompositeEncode=std::function<void(SDL_GPUCommandBuffer*,SDL_GPUTexture*,SDL_GPUTexture*,const std::vector<SDL_GPUTexture*>&)>;
  // Bounded graph arena; all parents stay pinned through the consuming fence.
  bool submit_graph(FrameToken,const std::vector<GraphTextureInput>&,const CompositeEncode&);
  // Renew a private graph reservation after its last scheduled use. Waits only
  // for the submission and same-output consumers that still pin this target.
  FrameToken renew_graph(FrameToken);
  void trim_graph(std::uint64_t output,unsigned reusable);
  bool graph_upload_budget(std::uint64_t bytes,unsigned additions);
  bool prepare_graph_uploads(std::uint64_t output,const std::vector<FrozenDraw>&,std::uint64_t bytes,unsigned additions);
  void release_graph_uploads(std::uint64_t output);
  bool submit_composite(FrameToken,const CompositeEncode&);
  using HistoryEncode=std::function<void(SDL_GPUCommandBuffer*,SDL_GPUTexture*,SDL_GPUTexture*,SDL_GPUTexture*,const std::vector<SDL_GPUTexture*>&)>;
  /// Keep an effect result pinned through this history submission's fence.
  bool bind_effect(FrameToken history, unsigned index, FrameToken effect);
  bool submit_history(FrameToken,FrameToken previous,const HistoryEncode&);
  bool cancel(FrameToken);
  bool release(FrameToken);
  bool retain_admission(FrameToken,std::shared_ptr<const void>);
  enum class Completion { failed, pending, ready };
  Completion completion(FrameToken);
  bool read(FrameToken,std::vector<unsigned char>&,unsigned *nv12_stride=nullptr);
  bool materialize(FrameToken,std::vector<unsigned char>&); // Explicit CPU consumer, may wait.
  enum class Present { failed, deferred, submitted };
  Present present(FrameToken,SDL_Window*);
  Present present_contained(FrameToken,SDL_Window*);
  struct ReviewLayer { SDL_FRect image; SDL_GPUTexture *overlay; };
  Present present(FrameToken,SDL_Window*,const ReviewLayer*);
  bool bind_window(std::uint64_t output,SDL_Window*);
  bool available(std::uint64_t output); // Poll only; never materialize or wait.
  void detach(std::uint64_t output);
  void poll();
  bool drain();
  void abandon();
  const UploadCounters &uploads() const;
  const ResourceStats &stats() const;
#ifdef FREEJ_GPU_TESTING
  void defer_present_for_test(int mode) { defer_present_=mode; }
  void hold_completions(bool value) { hold_=value; }
  void hold_upload_completions_for_test(bool value) { uploads_.hold_completions_for_test(value); }
  void fail_allocation_after(int value) { fail_after_=value; }
  void fail_submit_for_test() { fail_submit_=true; }
  void fail_wait_for_test() { fail_wait_=true; }
  void abort_submissions_for_test(unsigned count) { abort_submits_=count; }
  void admission_pressure_for_test(unsigned count,bool budget) { pressure_=count;pressure_budget_=budget; }
  void throw_encode_for_test() { throw_encode_=true; }
  void throw_present_for_test() { throw_present_=true; }
  void throw_read_for_test() { throw_read_=true; }
  bool held_for_test() const { return hold_; }
  bool hold_frame_for_test(FrameToken,bool);
  void hold_output_for_test(std::uint64_t output,bool value) {
    if(value)held_outputs_.insert(output);else held_outputs_.erase(output);
  }
#endif
private:
  Present present(FrameToken,SDL_Window*,const ReviewLayer*,bool contain);
  struct Slot;
  struct Output;
  struct Presentation;
  std::unique_ptr<Presentation> presentation_;
  std::unique_ptr<Nv12Converter> nv12_;
  Slot *find(FrameToken);
  Slot *locate(FrameToken);
  void unpin_parent(Slot&);
  void reset(Slot&);
  std::uint64_t history_reserve(std::uint64_t output,std::uint64_t pending,const Slot *reading=nullptr) const;
  bool allowed_allocation();
  SDL_GPUDevice *device_;
  std::uint64_t epoch_,serial_=0;
  ResourceStats &stats_;
  std::function<void()> lost_callback_;
  std::function<bool()> alive_;
  UploadCounters upload_counters_;
  UploadCache uploads_;
  std::map<std::uint64_t,std::vector<UploadResult>> graph_uploads_;
  std::map<std::uint64_t,std::unique_ptr<Output>> outputs_;
  struct WindowBinding { SDL_Window *window; SDL_WindowID lifetime; };
  std::map<std::uint64_t,WindowBinding> windows_;
  bool lost_=false,encoding_=false,destroying_=false;
#ifdef FREEJ_GPU_TESTING
  int defer_present_=0;
  bool hold_=false;
  std::set<std::uint64_t> held_outputs_;
  int fail_after_=-1;
  bool fail_submit_=false,fail_wait_=false;
  unsigned abort_submits_=0;
  unsigned pressure_=0;bool pressure_budget_=false;
  bool throw_encode_=false,throw_present_=false,throw_read_=false;
#endif
};
}
