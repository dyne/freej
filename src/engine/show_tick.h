// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "frame_storage.h"
#include <utility>

namespace freej_engine {

inline bool show_tick_pending(std::int64_t index, std::int64_t end) {
  return index >= 0 && (end < 0 || index < end);
}

// The host owns the clock and runs the script and output operations on its
// existing threads. A thrown operation never publishes a completed tick.
template<class Work>
bool advance_show_tick(std::int64_t &index, std::int64_t end, Work work) {
  if (!show_tick_pending(index, end) || !work(index)) return false;
  ++index;
  return true;
}

// Used under the receiving host's lock when the producer runs separately.
// The slot never waits or enters JavaScript.
class ShowFrameSlot {
public:
  bool rewinds(std::int64_t index) const { return index < requested_; }
  void request(std::int64_t index) { requested_ = index; }
  void stop() { stopped_ = true; }
  bool stopped() const { return stopped_; }
  bool requested(std::int64_t index) const { return requested_ >= index; }
  bool passed(std::int64_t index) const { return requested_ > index; }
  void publish(std::int64_t index, FrameLease picture) {
    published_ = index;
    picture_ = std::move(picture);
  }
  FrameLease snapshot(std::int64_t index) const {
    return index == published_ && !stopped_ ? picture_ : FrameLease{};
  }
  void clear() { *this = {}; }

private:
  std::int64_t requested_ = -1;
  std::int64_t published_ = -1;
  bool stopped_ = false;
  FrameLease picture_;
};

}
