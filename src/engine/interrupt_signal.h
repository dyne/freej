#pragma once

#include <atomic>
#include <cerrno>
#include <csignal>
#include <system_error>

namespace freej_engine {

// One foreground command owns interrupt signals at a time. The handler only records it
// so normal threads can cancel work and run their usual cleanup.
class InterruptSignal {
public:
  explicit InterruptSignal(bool terminate = false) : terminate_(terminate) {
    requested_.store(0, std::memory_order_relaxed);
#ifdef _WIN32
    previous_=std::signal(SIGINT,record);
    if (terminate_) previous_term_=std::signal(SIGTERM,record);
#else
    struct sigaction action{};
    action.sa_handler = record;
    sigemptyset(&action.sa_mask);
    if (::sigaction(SIGINT, &action, &previous_) < 0)
      throw std::system_error(errno, std::generic_category(), "install interrupt handler");
    if (terminate_ && ::sigaction(SIGTERM, &action, &previous_term_) < 0) {
      const auto failure=errno;
      ::sigaction(SIGINT,&previous_,nullptr);
      throw std::system_error(failure,std::generic_category(),"install termination handler");
    }
#endif
  }
  ~InterruptSignal() {
#ifdef _WIN32
    if (terminate_) std::signal(SIGTERM,previous_term_);
    std::signal(SIGINT,previous_);
#else
    if (terminate_) ::sigaction(SIGTERM,&previous_term_,nullptr);
    ::sigaction(SIGINT, &previous_, nullptr);
#endif
    requested_.store(0, std::memory_order_relaxed);
  }
  InterruptSignal(const InterruptSignal &) = delete;
  InterruptSignal &operator=(const InterruptSignal &) = delete;

  static bool requested() { return requested_.load(std::memory_order_relaxed) != 0; }

private:
  static void record(int) noexcept { requested_.store(1, std::memory_order_relaxed); }

  static_assert(std::atomic<std::sig_atomic_t>::is_always_lock_free);
  inline static constinit std::atomic<std::sig_atomic_t> requested_{0};
  bool terminate_;
#ifdef _WIN32
  using Handler=void(*)(int);
  Handler previous_{},previous_term_{};
#else
  struct sigaction previous_{},previous_term_{};
#endif
};

}
