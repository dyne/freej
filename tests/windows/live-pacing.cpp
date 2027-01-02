#include "engine/live_pacing.h"
#include <array>
#include <iostream>
#include <limits>
#include <numeric>
#include <string>
#include <vector>

using freej_engine::LiveDeadline;
using freej_engine::legacy_live_delay;
using Tick = LiveDeadline::Tick;
using namespace std::chrono_literals;
namespace {
#ifdef FREEJ_PACING_ORACLE_DOUBLE
using OracleFloat = double;
#else
using OracleFloat = long double;
#endif
void require(bool ok, const char *message) {
  if (!ok) throw std::runtime_error(message);
}
Tick at(OracleFloat seconds) { return Tick(std::llround(seconds * 1000000000)); }
void near(Tick actual, Tick expected, std::int64_t tolerance = 1) {
  require(std::abs((actual - expected).count()) <= tolerance, "fake-clock deadline mismatch");
}
struct Show {
  LiveDeadline schedule;
  Tick now{}, origin{};
  std::vector<Tick> releases;
  unsigned js = 0, renders = 0, presents = 0, waits = 0;
  explicit Show(double fps, Tick start = {}) : now(start), origin(start) { schedule.configure(fps, now); }
  Tick step(Tick js_work, Tick native_work, Tick present, Tick oversleep = {}) {
    ++js; now += js_work;
    ++renders; now += native_work;
    ++presents; now += present;
    auto delay = schedule.budget(now);
    if (delay > Tick::zero()) { ++waits; now += delay + oversleep; }
    schedule.released(now);
    releases.push_back(now);
    require(js == renders && js == presents && js == releases.size(), "a JS step was dropped or repeated");
    return delay;
  }
};
void rate(double fps) {
  Show show(fps);
  for (int i = 1; i <= 1000; ++i) {
    show.step(at(.001), at(.001), {});
    near(show.now, at(i / static_cast<OracleFloat>(fps)));
  }
  require(show.js == 1000 && show.waits == 1000, "rate case did not release every step");
}
void work() {
  Show show(30);
  near(show.step(6ms, 3ms, 1ms), Tick(23333334));
  near(show.now, Tick(33333334));
  // The actual rounded legacy request adds 33ms to the same 10ms of work.
  require(10ms + legacy_live_delay(30) == 43ms, "legacy work-plus-sleep changed");
  require(43ms - show.now > 9ms, "oracle cannot discriminate the fixed-delay bug");
}
void present() {
  Show show(30);
  near(show.step(4ms, 2ms, 20ms), Tick(7333334));
  require(show.step(4ms, 2ms, 34ms) == 0ns, "blocking present caused a second limiter wait");
  near(show.step(1ms, 1ms, {}), Tick(24666666));
  require(show.js == 3 && show.presents == 3, "present case dropped script work");
}
void overruns() {
  LiveDeadline slots;
  slots.configure(30,0ns);
  if (slots.released(101ms)!=2 || slots.released(134ms)!=0)
    throw std::runtime_error("incorrect skipped deadlines");
  Show show(30);
  require(show.step(20ms, 20ms, {}) == 0ns, "over-budget work received an extra delay");
  near(show.now, 40ms);
  near(show.step(1ms, 1ms, {}), Tick(24666667));
  require(show.step(10s, {}, {}) == 0ns, "long stall requested catch-up wait");
  auto next = show.step(1ms, 1ms, {});
  require(next > 0ns && next <= Tick(33333334), "stall caused a burst or unbounded debt");
  require(show.js == 4 && show.waits == 2, "stall lost JS steps or busy spun");
  // Even an hour of expired slots requires one policy call, with no replay.
  require(show.step(1h, {}, {}) == 0ns, "hour stall incurred extra delay");
  require(show.step({}, {}, {}) > 0ns, "expired deadlines were replayed as a burst");
}
void jitter() {
  Show show(60);
  for (int i = 1; i <= 1200; ++i) {
    const auto jitter = Tick((i % 7) * 100001);
    auto delay = show.step(Tick((i % 5) * 100000), 1ms, 2ms, jitter);
    require(delay > 0ns, "small jitter incorrectly exhausted the budget");
    near(show.now - jitter, at(i / 60.0L));
    show.schedule.configure(60, show.now); // Repeating the rate must not reset.
  }
  // A coarse/early wake rechecks the same deadline, not the next one.
  LiveDeadline schedule; schedule.configure(30, 0ns);
  near(schedule.budget(10ms), Tick(23333334));
  near(schedule.budget(20ms), Tick(13333334));
  near(schedule.budget(Tick(33333334)), 0ns);
}
void drift() {
  for (double fps : {1., 24., 30., 60., 120., 240., 30000. / 1001.}) {
    Show show(fps);
    const int steps = int(std::ceil(600 * fps));
    for (int i = 1; i <= steps; ++i) {
      show.step(100us, 100us, 100us);
      near(show.now, at(i / static_cast<OracleFloat>(fps)));
    }
    require(show.js == unsigned(steps), "ten-minute case lost JS steps");
  }
  // A tempting rounded-period deadline still drifts by six seconds at 30Hz.
  require(18000 * legacy_live_delay(30) == 594s, "rounded drift control changed");
  require(600s - 18000 * legacy_live_delay(30) == 6s, "drift oracle missed rounded periods");
}
void resets() {
  Show show(30);
  show.step(10ms, {}, {});
  show.now += 10ms;
  show.schedule.configure(30, show.now);
  near(show.schedule.budget(show.now), Tick(23333333));
  show.schedule.configure(60, show.now);
  near(show.schedule.budget(show.now), Tick(16666667));
  // Re-entry, pause and switching clock domains each discard old debt.
  for (auto idle : {1s, 60s, 86400s}) {
    show.schedule.reset(); show.now += idle;
    show.schedule.configure(60, show.now);
    near(show.schedule.budget(show.now + 10ms), Tick(6666667));
  }
  show.schedule.configure(60, 2ms); // Regressing monotonic source rebases.
  near(show.schedule.budget(3ms), Tick(15666667));
  near(show.schedule.budget(0ns), Tick(16666667)); // Regression during work.
  show.schedule.released(1ms);
  require(show.schedule.budget(1ms) > 0ns, "clock regression produced catch-up work");
  LiveDeadline jump; jump.configure(30, 100ms);
  jump.budget(110ms); jump.released(0ns);
  near(jump.budget(0ns), Tick(33333334));
  LiveDeadline configured; configured.configure(30, 0ns);
  configured.configure(30, 10ms);
  near(configured.budget(5ms), Tick(33333334));
}
void boundaries() {
  std::uint64_t checked = 0;
  for (std::int64_t fps = 1; fps <= 240; ++fps) {
    const auto step = 1000000000LL / std::gcd(1000000000LL, fps);
    for (auto boundary = step * 2; boundary <= 3600000000000LL; boundary += step * 37) {
      for (auto delta : {-1, 0, 1}) {
        const auto elapsed = boundary + delta;
        LiveDeadline schedule; schedule.configure(double(fps), 0ns);
        require(schedule.budget(Tick(elapsed)) == 0ns, "overrun received a wait before release");
        schedule.released(Tick(elapsed));
        // Independent small-integer oracle: products fit int64_t in this
        // one-hour range. Check exact boundaries and both adjacent ticks.
        const auto next = elapsed * fps / 1000000000LL + 1;
        const auto target = (next * 1000000000LL + fps - 1) / fps;
        require(schedule.budget(Tick(elapsed)) == Tick(target - elapsed),
                "expired boundary replayed or nearby fractional phase lost");
        ++checked;
      }
    }
    LiveDeadline first; first.configure(double(fps), 0ns);
    const auto target = (1000000000LL + fps - 1) / fps;
    require(first.budget(Tick(target - 1)) == 1ns && first.budget(Tick(target)) == 0ns,
            "first deadline was rounded to the wrong clock tick");
  }
  std::cout << "boundary checks=" << checked << " rates=240 neighbours=-1,0,+1ns\n";
}
void fractional_boundaries() {
  std::uint64_t checked = 0;
  for (auto [num, den] : {std::pair{33LL, 2LL}, {59LL, 2LL}, {3069LL, 128LL}}) {
    const auto scale = 1000000000LL * den;
    const auto step = scale / std::gcd(scale, num);
    for (auto boundary = step * 2; boundary <= 3600000000000LL; boundary += step * 37) {
      for (auto delta : {-1, 0, 1}) {
        const auto elapsed = boundary + delta;
        LiveDeadline schedule; schedule.configure(double(num) / den, 0ns);
        require(schedule.budget(Tick(elapsed)) == 0ns, "fractional overrun received a wait");
        schedule.released(Tick(elapsed));
        const auto next = elapsed * num / scale + 1;
        const auto target = (next * scale + num - 1) / num;
        require(schedule.budget(Tick(elapsed)) == Tick(target - elapsed), "binary-fraction deadline mismatch");
        ++checked;
      }
    }
  }
  std::cout << "fractional boundary checks=" << checked << " rates=3 neighbours=-1,0,+1ns\n";
}
void midnight() {
  Show early(30), late(30, at(86400 - .01L)), long_uptime(30, Tick(5000000000000000000LL));
  for (int i = 0; i < 300; ++i) {
    const auto delay = early.step(3ms, 5ms, 2ms);
    near(delay, late.step(3ms, 5ms, 2ms));
    near(delay, long_uptime.step(3ms, 5ms, 2ms));
    near(early.now, late.now - late.origin);
    near(early.now, long_uptime.now - long_uptime.origin);
  }
}
void legacy() {
  const std::array<int, 6> rates{1, 24, 30, 60, 120, 240};
  const std::array<int, 6> rounded{1000, 42, 33, 17, 8, 4};
  for (unsigned i = 0; i < rates.size(); ++i) {
    require(legacy_live_delay(rates[i]).count() == rounded[i], "legacy rounding differs from lround");
    const auto release = 10ms + legacy_live_delay(rates[i]);
    require(release > legacy_live_delay(rates[i]), "legacy control omitted work");
  }
  require(legacy_live_delay(16) == 63ms, "legacy half-millisecond rounding changed");
}
void invalid() {
  for (double fps : {0., -1., 241., std::numeric_limits<double>::infinity(),
                     std::numeric_limits<double>::quiet_NaN()}) {
    bool deadline = false, legacy = false;
    try { LiveDeadline schedule; schedule.configure(fps, 0ns); } catch (const std::invalid_argument &) { deadline = true; }
    try { legacy_live_delay(fps); } catch (const std::invalid_argument &) { legacy = true; }
    require(deadline && legacy, "invalid rate reached duration arithmetic");
  }
  LiveDeadline schedule;
  bool rejected = false;
  try { schedule.budget(0ns); } catch (const std::logic_error &) { rejected = true; }
  require(rejected, "unanchored schedule was used");
}
}
int main(int argc, char **argv) {
  try {
    require(argc == 2, "expected one case name");
    const std::string name = argv[1];
    if (name.starts_with("rate-")) rate(std::stod(name.substr(5)));
    else if (name == "work") work();
    else if (name == "present") present();
    else if (name == "overruns") overruns();
    else if (name == "jitter") jitter();
    else if (name == "drift") drift();
    else if (name == "resets") resets();
    else if (name == "boundaries") boundaries();
    else if (name == "fractional-boundaries") fractional_boundaries();
    else if (name == "midnight") midnight();
    else if (name == "legacy") legacy();
    else if (name == "invalid") invalid();
    else throw std::runtime_error("unknown case");
    std::cout << "PASS " << name << " fake-clock only; no native cadence measurement\n";
    return 0;
  } catch (const std::exception &error) {
    std::cerr << "FAIL " << (argc > 1 ? argv[1] : "arguments") << ": " << error.what() << '\n';
    return 1;
  }
}
