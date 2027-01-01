#pragma once
#include "device_owner.h"
#include "resources.h"
#include "../editor/sequence_preview.h"
namespace freej_gpu {
std::shared_ptr<const freej_edit::SequencePreview> prepared_editor_picture(const freej_engine::CompositionLease&);
FrameAdmission render_editor_preview(DeviceOwner&,std::uint64_t output,const freej_edit::SequencePreview&,bool download=false,
                                    std::shared_ptr<const void> admission={},unsigned slots=2,bool prefer_nv12=false);
FrameAdmission submit_editor_picture(DeviceOwner&,std::uint64_t output,const freej_engine::CompositionLease&,
                                    bool download,unsigned slots=2,bool prefer_nv12=false);
struct EditorPreviewOutput {
  freej_engine::CompositionRequest request;
  FrameToken token;
  freej_engine::FrameLease pixels;
  freej_engine::PreparedPictureLease admission;
  std::shared_ptr<const void> session;
  std::uint64_t ticket=0;
};
// Native owner only, except stop(). Request authority is checked again for
// every final consumer. Stop invalidates immediately and never waits on GPU.
class EditorPreviewSession final {
public:
  EditorPreviewSession(DeviceOwner&,std::uint64_t output);
  ~EditorPreviewSession();
  EditorPreviewSession(const EditorPreviewSession&)=delete;
  EditorPreviewSession& operator=(const EditorPreviewSession&)=delete;
  void expect(const freej_engine::CompositionRequest&);
  // Call on the owner before evaluate/retry: fence retirement releases the
  // clock admissions. Queries completion only; never waits for GPU progress.
  bool poll();
  EditorPreviewOutput submit(const freej_engine::CompositionLease&,bool download=false);
  bool current(const EditorPreviewOutput&) const;
  bool observe(const EditorPreviewOutput&,std::vector<unsigned char>&);
  ResourcePool::Present present(const EditorPreviewOutput&,SDL_Window*);
  void release(EditorPreviewOutput&);
  void stop() noexcept {stopped_.store(true);}
  const char *reason() const {return reason_;}
private:
  DeviceOwner &owner_;
  std::uint64_t output_,epoch_,ticket_=0;
  std::shared_ptr<const void> identity_=std::make_shared<const int>(0);
  std::optional<freej_engine::CompositionRequest> expected_;
  std::weak_ptr<const freej_engine::CompositionRequest> expected_admission_;
  std::vector<std::weak_ptr<const freej_engine::CompositionRequest>> retired_admissions_;
  std::atomic<bool> stopped_{false};
  const char *reason_="none";
};
}
