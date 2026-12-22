#pragma once
#include "upload.h"
#include <array>
#include <functional>
#include <map>

namespace freej_gpu {
struct FrameToken {
  std::uint64_t epoch=0, output=0, serial=0;
  explicit operator bool() const { return serial!=0; }
};
struct FrameAdmission { FrameToken token; const char *reason="none"; };

// DeviceOwner owns this entire graph. Methods run only inside admitted native
// operations; returned tokens carry identities, never borrowed handles.
class ResourcePool final {
public:
  ResourcePool(SDL_GPUDevice*,std::uint64_t,ResourceStats&,std::function<void()> lost,std::function<bool()> alive);
  ~ResourcePool();
  FrameAdmission begin(std::uint64_t output,unsigned width,unsigned height,bool download,
                       const std::vector<FrozenDraw>& sources,bool scratch=false);
  using Encode=std::function<void(SDL_GPUCommandBuffer*,SDL_GPUTexture*,const std::vector<SDL_GPUTexture*>&)>;
  bool submit(FrameToken,const Encode&);
  using CompositeEncode=std::function<void(SDL_GPUCommandBuffer*,SDL_GPUTexture*,SDL_GPUTexture*,const std::vector<SDL_GPUTexture*>&)>;
  bool submit_composite(FrameToken,const CompositeEncode&);
  using HistoryEncode=std::function<void(SDL_GPUCommandBuffer*,SDL_GPUTexture*,SDL_GPUTexture*,SDL_GPUTexture*,const std::vector<SDL_GPUTexture*>&)>;
  bool submit_history(FrameToken,FrameToken previous,const HistoryEncode&);
  bool cancel(FrameToken);
  bool release(FrameToken);
  bool read(FrameToken,std::vector<unsigned char>&);
  bool materialize(FrameToken,std::vector<unsigned char>&); // Explicit CPU consumer, may wait.
  void detach(std::uint64_t output);
  void poll();
  bool drain();
  void abandon();
  const UploadCounters &uploads() const;
  const ResourceStats &stats() const;
#ifdef FREEJ_GPU_TESTING
  void hold_completions(bool value) { hold_=value; }
  void fail_allocation_after(int value) { fail_after_=value; }
  void fail_submit_for_test() { fail_submit_=true; }
  void fail_wait_for_test() { fail_wait_=true; }
  void abort_submissions_for_test(unsigned count) { abort_submits_=count; }
  bool held_for_test() const { return hold_; }
#endif
private:
  struct Slot;
  struct Output;
  Slot *find(FrameToken);
  Slot *locate(FrameToken);
  void unpin_parent(Slot&);
  void reset(Slot&);
  bool allowed_allocation();
  SDL_GPUDevice *device_;
  std::uint64_t epoch_,serial_=0;
  ResourceStats &stats_;
  std::function<void()> lost_callback_;
  std::function<bool()> alive_;
  UploadCounters upload_counters_;
  UploadCache uploads_;
  std::map<std::uint64_t,std::unique_ptr<Output>> outputs_;
  bool lost_=false,encoding_=false,destroying_=false;
#ifdef FREEJ_GPU_TESTING
  bool hold_=false;
  int fail_after_=-1;
  bool fail_submit_=false,fail_wait_=false;
  unsigned abort_submits_=0;
#endif
};
}
