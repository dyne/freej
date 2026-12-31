// SPDX-License-Identifier: GPL-3.0-or-later
#include "editor_export.h"
#include "editor_preview.h"
#include "../engine/frame_diagnostics.h"

namespace freej_gpu {
namespace {
// File delivery needs a completed picture in system memory for FFmpeg.
// Reuse the review shader and the exact same resolved source snapshots.
class EditorExport final : public freej_edit::ExportGpu {
  DeviceOwner owner_{configured_editor_budget()};
  std::unique_ptr<EditorPreviewSession> session_;
  std::vector<unsigned char> rgba_;
public:
  EditorExport() {
    const auto probe = owner_.start(Mode::vulkan);
    if (owner_.state() != DeviceState::ready)
      throw freej_edit::Error("unavailable_capability", "/gpu",
                            "Vulkan composition unavailable: " + probe.stage + " " + probe.error);
    session_ = std::make_unique<EditorPreviewSession>(owner_, 1);
  }

  std::uint64_t submitted_draws() const override { return owner_.editor_draws(); }
  std::optional<Memory> memory() const override {
    const auto stats=owner_.resource_stats();
    return Memory{stats.peak_bytes,stats.limit};
  }

  const unsigned char *compose(const freej_engine::CompositionLease &tick,std::size_t bytes) override {
    session_->expect(tick->request);
    EditorPreviewOutput output;
    {
      namespace observation=freej_engine::observation;
      observation::Phase submit(observation::Stage::cpu_submit,{std::uint64_t(tick->request.frame),{}});
      const auto before=submitted_draws();
      output=session_->submit(tick,true);
      if (output.token) submit.count(observation::Counter::calls,submitted_draws()-before);
    }
    if (!output.token) throw freej_edit::Error("output_error", "/gpu", session_->reason());
    bool complete = false;
    owner_.operate(owner_.generation(), [&](auto *) {
      complete = owner_.resources(owner_.generation()).drain();
    });
    const bool read = complete && session_->observe(output, rgba_);
    session_->release(output);
    session_->poll();
    if (!read || rgba_.size() != bytes)
      throw freej_edit::Error("output_error", "/gpu", "incomplete Vulkan picture");
    return rgba_.data();
  }
};
}
std::unique_ptr<freej_edit::ExportGpu> create_editor_export() {
  return std::make_unique<EditorExport>();
}
}
