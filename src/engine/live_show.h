#pragma once
#include "live_pacing.h"
#include "../show_export.h"

namespace freej_engine {
// Bound to the startup viewport. A live sink never sets show_frame_output,
// which belongs exclusively to the indexed evaluator.
struct LiveShow {
  std::unique_ptr<freej_show::LiveRecording> recording;
  bool deadline = false;
  LiveDeadline clock;
  static LiveDeadline::Tick now() {
    return std::chrono::duration_cast<LiveDeadline::Tick>(std::chrono::steady_clock::now().time_since_epoch());
  }
};
}
