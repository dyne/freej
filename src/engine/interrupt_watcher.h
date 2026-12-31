// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <stop_token>
#include <thread>

namespace freej_engine {

// One watcher per foreground operation. Only the signal flag is read across
// threads. The operation's ordinary stop callbacks take care of owner wakeup.
class InterruptWatcher {
public:
  InterruptWatcher(bool enabled,bool (*requested)())
    : interrupted_(enabled ? std::stop_source{} : std::stop_source{std::nostopstate}) {
    if (enabled) watcher_=std::jthread([this,requested](std::stop_token done) {
      while (!done.stop_requested()) {
        if (requested()) {
          interrupted_.request_stop();
          return;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
      }
    });
  }
  InterruptWatcher(const InterruptWatcher &)=delete;
  InterruptWatcher &operator=(const InterruptWatcher &)=delete;

  std::stop_token token() const { return interrupted_.get_token(); }

private:
  std::stop_source interrupted_;
  std::jthread watcher_;
};

}
