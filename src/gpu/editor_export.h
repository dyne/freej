// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "editor_preview.h"

namespace freej_gpu {
// File delivery needs a completed picture in system memory for FFmpeg.
// Reuse the review shader and the exact same resolved source snapshots.
class EditorExport {
  DeviceOwner owner_;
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

  const unsigned char *compose(const freej_engine::CompositionLease &tick, std::size_t bytes) {
    session_->expect(tick->request);
    auto output = session_->submit(tick, true);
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
