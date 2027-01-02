#pragma once
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <limits>
#include <stdexcept>

namespace freej_engine {
enum class LivePacing { deadline, legacy };
// Private live single-step policy. The host supplies monotonic timestamps and
// performs interruptible waits; this helper neither sleeps nor advances JS or
// the audio/sample clock. Call configure before the first release to JS, budget
// after all JS/native/present work, and released at the actual return to JS.
class LiveDeadline {
public:
  using Tick = std::chrono::nanoseconds;

  void reset() { active_ = false; }

  // Re-entry, pause/resume and clock-source changes require reset(). Repeating
  // the same rate preserves phase, including when set_fps is called each step.
  void configure(double fps, Tick now) {
    if (!std::isfinite(fps) || fps < 1 || fps > 240)
      throw std::invalid_argument("live frame rate must be in [1, 240]");
    if (!active_ || fps != fps_ || now < last_) {
      fps_ = fps;
      // Preserve the supplied double exactly as numerator / 2^shift. Both
      // boundary decisions below then use integers, including on MSVC where
      // long double has no more precision than double.
      static_assert(std::numeric_limits<double>::radix == 2 &&
                    std::numeric_limits<double>::digits <= 53);
      int exponent;
      const auto fraction = std::frexp(fps, &exponent);
      numerator_ = static_cast<std::uint64_t>(std::ldexp(fraction, std::numeric_limits<double>::digits));
      shift_ = std::numeric_limits<double>::digits - exponent;
      while (shift_ && !(numerator_ & 1)) { numerator_ >>= 1; --shift_; }
      anchor_ = now;
      next_ = 1;
      active_ = true;
    }
    last_ = now;
  }

  Tick budget(Tick now) {
    observe(now);
    const auto elapsed = offset(now);
    const auto deadline = target();
    // Round only the absolute deadline up to the nanosecond tick. A caller can
    // recheck an early wake without consuming a deadline.
    return deadline > elapsed ? Tick(deadline - elapsed) : Tick::zero();
  }

  /// Return the number of expired slots skipped beyond the current step.
  std::uint64_t released(Tick now) {
    if (observe(now)) return 0;
    // Discard expired deadlines, never script steps. Computing the slot in one
    // operation avoids catch-up loops after arbitrarily long stalls. Keep the
    // original fractional phase rather than accumulating rounded sleep times.
    const auto elapsed = offset(now);
    const auto following = divide(right(product(elapsed, numerator_), shift_), billion) + 1;
    const auto previous = next_;
    next_ = following > next_ ? following : next_ + 1;
    return next_ - previous - 1;
  }

private:
  bool active_ = false;
  double fps_ = 0;
  std::uint64_t numerator_ = 0;
  unsigned shift_ = 0;
  Tick anchor_{}, last_{};
  std::uint64_t next_ = 1;

  static constexpr std::uint64_t billion = 1000000000;
  struct Wide { std::uint64_t high, low; };

  // Portable 128-bit intermediates, also usable by MSVC without __int128.
  // At 1..240 Hz over a signed-nanosecond interval the largest product uses
  // at most 125 bits. Divisors use at most 53 bits and quotients fit uint64_t.
  static Wide product(std::uint64_t a, std::uint64_t b) {
    const auto low = std::uint64_t(std::uint32_t(a)) * std::uint32_t(b);
    const auto cross_a = (a >> 32) * std::uint32_t(b);
    const auto cross_b = std::uint32_t(a) * (b >> 32);
    const auto middle = (low >> 32) + std::uint32_t(cross_a) + std::uint32_t(cross_b);
    return {(a >> 32) * (b >> 32) + (cross_a >> 32) + (cross_b >> 32) + (middle >> 32),
            (middle << 32) | std::uint32_t(low)};
  }
  static Wide left(Wide value, unsigned shift) {
    if (!shift) return value;
    return {(value.high << shift) | (value.low >> (64 - shift)), value.low << shift};
  }
  static Wide right(Wide value, unsigned shift) {
    if (!shift) return value;
    return {value.high >> shift, (value.low >> shift) | (value.high << (64 - shift))};
  }
  static std::uint64_t divide(Wide value, std::uint64_t divisor, bool round_up = false) {
    std::uint64_t quotient = 0, remainder = 0;
    for (int bit = 127; bit >= 0; --bit) {
      const auto digit = bit >= 64 ? (value.high >> (bit - 64)) & 1 : (value.low >> bit) & 1;
      remainder = (remainder << 1) | digit;
      const bool subtract = remainder >= divisor;
      if (subtract) remainder -= divisor;
      quotient = (quotient << 1) | subtract;
    }
    return quotient + (round_up && remainder != 0);
  }
  std::uint64_t target() const {
    return divide(left(product(next_, billion), shift_), numerator_, true);
  }
  std::uint64_t offset(Tick now) const {
    return static_cast<std::uint64_t>((now - anchor_).count());
  }
  bool observe(Tick now) {
    if (!active_) throw std::logic_error("configure live pacing before use");
    const bool backwards = now < last_;
    if (backwards) {
      anchor_ = now;
      next_ = 1;
    }
    last_ = now;
    return backwards;
  }
};

// Historical Windows run(0) requests a rounded full period after all work.
inline std::chrono::milliseconds legacy_live_delay(double fps) {
  if (!std::isfinite(fps) || fps < 1 || fps > 240)
    throw std::invalid_argument("live frame rate must be in [1, 240]");
  return std::chrono::milliseconds(std::lround(1000 / fps));
}

// JS-worker policy. SDL/render/audio work stays inside Work on the event owner.
// Now and Wait are injected by tests; production uses steady_clock and SDL's
// ordinary sleep. No timer-resolution changes or active spinning are needed.
class LiveStep {
public:
  using Tick = LiveDeadline::Tick;
  static constexpr Tick wait_quantum = std::chrono::milliseconds(1);
  explicit LiveStep(LivePacing mode = LivePacing::deadline) : mode_(mode) {}
  void reset() { deadline_.reset(); active_ = false; }
  void enter(Tick now) { reset(); deadline_.configure(fps_, now); active_ = true; }
  void rate(double fps, Tick now) {
    // Validate even while suspended, without arming a live/export clock.
    legacy_live_delay(fps);
    fps_ = fps;
    if (active_) deadline_.configure(fps, now);
  }
  bool uses_deadlines() const { return mode_ == LivePacing::deadline; }
  std::uint64_t released(Tick now) {
    if (active_) return deadline_.released(now);
    enter(now); // Return from a positive-duration run starts a fresh phase.
    return 0;
  }
  template<class Work, class Now, class Cancelled, class Wait>
  bool step(Work work, Now now, Cancelled cancelled, Wait wait) {
    try {
      if (cancelled()) { reset(); return false; }
      if (!active_) enter(now());
      work();
      auto previous = now();
      auto legacy_end = previous + legacy_live_delay(fps_);
      for (;;) {
        if (cancelled()) { reset(); return false; }
        const auto current = now();
        if (current < previous) legacy_end = current + legacy_live_delay(fps_);
        previous = current;
        const auto budget = mode_ == LivePacing::deadline ? deadline_.budget(current) :
                            std::max(Tick::zero(), legacy_end - current);
        if (budget == Tick::zero()) return true;
        wait(std::min(budget, wait_quantum));
      }
    } catch (...) { reset(); throw; }
  }
private:
  LivePacing mode_;
  LiveDeadline deadline_;
  double fps_ = 25;
  bool active_ = false;
};
}
