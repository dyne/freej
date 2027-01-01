// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "../editor/gpu_options.h"
#include "editor_preview.h"
#include <array>

namespace freej_gpu {
class EditorExport final : public freej_edit::ExportGpu {
public:
  explicit EditorExport(std::uint64_t budget=configured_editor_budget(),unsigned depth=max_in_flight,
                        bool prefer_nv12=false);
  ~EditorExport() override;
  bool can_submit() const override { return !stopped_ && size_<depth_; }
  bool submit(const freej_engine::CompositionLease&) override;
  freej_engine::CompositionLease receive(Picture&,bool wait=true,
                                        const std::function<bool()> &cancelled={}) override;
  std::uint64_t submitted_draws() const override { return owner_.editor_draws(); }
  std::optional<Stats> stats() const override;
#ifdef FREEJ_GPU_TESTING
  DeviceOwner &owner_for_test() { return owner_; }
  FrameToken token_for_test(unsigned offset) const { return slots_.at((head_+offset)%slots_.size()).token; }
  void close_for_test() { close(); }
#endif
private:
  struct Slot { freej_engine::CompositionLease tick; FrameToken token; };
  void close() noexcept;
  DeviceOwner owner_;
  std::uint64_t epoch_=0;
  const unsigned slots_count_;
  const bool prefer_nv12_;
  unsigned depth_,head_=0,size_=0;
  bool stopped_=false;
  std::uint64_t completion_stalls_=0,admission_stalls_=0,copied_bytes_=0;
  std::optional<freej_engine::CompositionRequest> last_submitted_;
  std::array<Slot,max_in_flight> slots_{};
  static constexpr std::uint64_t output=1;
};

std::unique_ptr<freej_edit::ExportGpu> create_editor_export(bool prefer_nv12);
}
