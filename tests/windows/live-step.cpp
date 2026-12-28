#include "windows/pacing_options.h"
#include "windows/gpu_options.h"
#include <iostream>
#include <string>
#include <vector>

using namespace std::chrono_literals;
using freej_windows::LivePacing;
using freej_windows::LiveStep;
using Tick = LiveStep::Tick;
namespace {
void require(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
struct Show {
  LiveStep pacing;
  Tick now{}, slept{};
  bool cancelled = false;
  unsigned js = 0, renders = 0, presents = 0, polls = 0;
  std::int64_t audio_clock = 0;
  explicit Show(LivePacing mode = LivePacing::deadline, double fps = 30) : pacing(mode) {
    pacing.rate(fps, now); pacing.enter(now);
  }
  bool step(Tick js_work, Tick queue, Tick native, Tick present) {
    ++js; now += js_work;
    auto done = pacing.step([&] {
      now += queue; ++renders; now += native; ++presents; now += present;
    }, [&] { return now; }, [&] { return cancelled; }, [&](Tick wait) {
      require(wait > 0ns && wait <= LiveStep::wait_quantum, "unbounded wait or busy spin");
      slept += wait; now += wait; ++polls;
    });
    if (done) pacing.released(now);
    return done;
  }
};
void work() {
  Show show;
  require(show.step(6ms, 2ms, 1ms, 1ms), "first step failed");
  require(show.slept == Tick(23333334) && show.now == Tick(33333334), "JS/queue/draw/present omitted from budget");
  require(show.js == 1 && show.renders == 1 && show.presents == 1 && show.polls == 24, "work replay or unbounded wait");
  Show legacy(LivePacing::legacy);
  legacy.step(6ms, 2ms, 1ms, 1ms);
  require(legacy.slept == 33ms && legacy.now == 43ms, "legacy rounded post-work delay changed");
}
void present() {
  Show show;
  show.step(2ms, 1ms, 1ms, 40ms);
  require(show.slept == 0ns && show.now == 44ms, "blocking present got a second full wait");
  show.step(1ms, {}, 1ms, {});
  require(show.now == Tick(66666667), "overrun did not retain the next fractional phase");
}
void rates() {
  Show show;
  for (int i = 1; i <= 90; ++i) {
    show.pacing.rate(30, show.now);
    show.step(3ms, 2ms, 1ms, 2ms);
    require(show.now.count() == (std::int64_t(i) * 1000000000 + 29) / 30,
            "same-rate set_fps discarded phase");
  }
  // The launcher's changing request rebases only when the value changes.
  for (double fps : {24., 60., 120., 30., 240., 1.}) {
    const auto anchor = show.now;
    show.pacing.rate(fps, show.now);
    show.step(1ms, {}, 1ms, {});
    require((show.now - anchor).count() == std::int64_t(std::ceil(1000000000.0 / fps)),
            "changed rate retained obsolete debt");
  }
}
void lifecycle() {
  for (auto mode : {LivePacing::deadline, LivePacing::legacy}) {
    Show show(mode);
    show.step(3ms, {}, {}, {});
    // Positive-duration work and a pause/re-entry use the same suspension
    // boundary. The release back to JS anchors the following single step.
    show.pacing.reset(); show.now += 3s; show.pacing.released(show.now);
    const auto anchor = show.now;
    show.step(10ms, {}, {}, {});
    require(show.now - anchor == (mode == LivePacing::deadline ? Tick(33333334) : 43ms),
            "re-entry inherited a stale deadline");
    show.pacing.reset(); show.now += 1h; show.pacing.enter(show.now);
    show.step({}, {}, {}, {});
    require(show.renders == 3 && show.presents == 3, "suspension replayed or lost work");
  }
}
void cancellation() {
  for (auto mode : {LivePacing::deadline, LivePacing::legacy}) {
    LiveStep policy(mode); Tick now{}; bool stop = false; int work = 0, polls = 0;
    policy.rate(1, now); policy.enter(now);
    const auto step = [&] {
      return policy.step([&] { ++work; now += 10ms; }, [&] { return now; }, [&] { return stop; },
        [&](Tick wait) { require(wait <= 1ms && wait > 0ns, "cancellation quantum not bounded");
          now += wait; ++polls; stop = true; });
    };
    require(!step() && polls == 1 && work == 1 && now == 11ms, "close event starved during wait");
    require(!step() && polls == 1 && work == 1, "cancelled worker rendered another frame");
    stop = false; policy.released(now); // A later explicit re-entry starts anew.
    require(!step() && work == 2 && polls == 2, "cancel did not reset the policy");
  }
}
void exceptions() {
  for (auto mode : {LivePacing::deadline, LivePacing::legacy}) {
    LiveStep policy(mode); Tick now{}; policy.rate(30, now); policy.enter(now);
    for (bool during_wait : {false, true}) {
      bool caught = false;
      try {
        policy.step([&] { now += 40ms; if (!during_wait) throw std::runtime_error("JS/native failure"); },
          [&] { return now; }, [] { return false; }, [](Tick) { throw std::runtime_error("wait failure"); });
      } catch (const std::runtime_error &) { caught = true; }
      // The first overrun can finish without a wait; force the exception via
      // a fresh phase when exercising a failing wait callback.
      if (during_wait && !caught) {
        policy.enter(now);
        try { policy.step([] {}, [&] { return now; }, [] { return false; },
                          [](Tick) { throw std::runtime_error("wait failure"); }); }
        catch (const std::runtime_error &) { caught = true; }
      }
      require(caught, "injected exception was not exercised");
      const auto anchor = now;
      require(policy.step([] {}, [&] { return now; }, [] { return false; }, [&](Tick wait) { now += wait; }),
              "policy did not recover from exception");
      require(now - anchor == (mode == LivePacing::deadline ? Tick(33333334) : 33ms), "exception left stale debt");
      policy.released(now);
    }
  }
}
void primary_clock() {
  // The work callback owns the played-sample clock, including early-drain
  // continuation. Pacing sees only monotonic wall time and never changes it.
  for (auto mode : {LivePacing::deadline, LivePacing::legacy}) {
    Show show(mode);
    for (auto played : {0, 480, 960, 960, 1440, 3000}) {
      show.audio_clock = played;
      show.step(10ms, 1ms, 2ms, 40ms);
      require(show.audio_clock == played, "pacing changed the audio-master clock");
    }
    require(show.renders == 6 && show.js == 6, "audio underrun lost script steps");
  }
}
void counts() {
  for (auto mode : {LivePacing::deadline, LivePacing::legacy}) {
    for (int rate : {30, 60}) {
      Show show(mode, rate);
      for (int n = 0; n < rate * 10; ++n) {
        show.step(10ms, 2ms, 2ms, n % 17 ? 1ms : 80ms);
      }
      require(show.js == unsigned(rate * 10) && show.renders == show.js && show.presents == show.js,
              "default/deadline/legacy changed sample count");
    }
  }
}
void options() {
  unsigned controls = 0;
  const auto check = [&](std::vector<std::wstring> values, int status, bool selected,
                         LivePacing mode, std::vector<std::wstring> retained) {
    values.insert(values.begin(), L"freej.exe"); std::vector<wchar_t *> argv;
    for (auto &value : values) argv.push_back(value.data());
    auto result = freej_windows::pacing_options(int(argv.size()), argv.data());
    require(result.status == status && result.stop == (status != 0), "pacing parse status mismatch");
    if (!status) {
      require(result.selected == selected && result.mode == mode, "pacing selector ignored");
      std::vector<std::wstring> actual;
      for (unsigned i = 1; i < result.arguments.size(); ++i) actual.emplace_back(result.arguments[i]);
      require(actual == retained, "selector consumed a path/value or changed its encoding");
      auto gpu = freej_windows::gpu_options(int(result.arguments.size()), result.arguments.data());
      require(gpu.status == 0, "pacing collided with GPU parsing");
    } else require(result.diagnostic.find("pacing") != std::string::npos, "missing parse diagnostic");
    ++controls;
  };
  check({L"-j", L"show 日本.js"}, 0, false, LivePacing::deadline, {L"-j", L"show 日本.js"});
  for (auto mode : {L"deadline", L"legacy"}) {
    auto policy = std::wstring(mode) == L"legacy" ? LivePacing::legacy : LivePacing::deadline;
    for (auto args : {std::vector<std::wstring>{std::wstring(L"--pacing=") + mode, L"-j", L"show.js"},
                      std::vector<std::wstring>{L"-j", L"show.js", L"--pacing", mode}})
      check(args, 0, true, policy, {L"-j", L"show.js"});
  }
  for (auto option : {L"-j", L"--show", L"-o", L"--output", L"--gpu", L"--fps", L"--duration", L"--frames"}) {
    // GPU's own value is validated by its parser; use its ordinary accepted
    // mode to check chaining and reserve selector-looking paths for other flags.
    if (std::wstring_view(option) == L"--gpu") {
      check({option, L"off", L"--pacing=legacy"}, 0, true, LivePacing::legacy, {option, L"off"});
    } else check({option, L"--pacing=legacy"}, 0, false, LivePacing::deadline, {option, L"--pacing=legacy"});
  }
  check({L"--size", L"--pacing=legacy", L"--pacing=deadline"}, 0, false, LivePacing::deadline,
        {L"--size", L"--pacing=legacy", L"--pacing=deadline"});
  for (const auto &bad : std::vector<std::vector<std::wstring>>{
      {L"--pacing"}, {L"--pacing="}, {L"--pacing=auto"}, {L"--pacing=Deadline"}, {L"--pacing=legacy "},
      {L"--pacing-extra"}, {L"--pacing-info"}, {L"--pacing=legacy", L"--pacing=legacy"},
      {L"--pacing", L"deadline", L"-j", L"show.js", L"--pacing=legacy"}})
    check(bad, 2, false, LivePacing::deadline, {});
  std::cout << "real wide parser controls=" << controls << '\n';
}
}
int main(int argc, char **argv) {
  try {
    require(argc == 2, "expected one integration case");
    const std::string name = argv[1];
    if (name == "work") work(); else if (name == "present") present();
    else if (name == "rates") rates(); else if (name == "lifecycle") lifecycle();
    else if (name == "cancel") cancellation(); else if (name == "exceptions") exceptions();
    else if (name == "primary-clock") primary_clock(); else if (name == "counts") counts();
    else if (name == "options") options(); else throw std::runtime_error("unknown case");
    std::cout << "PASS live-step " << name << " injected clock only\n"; return 0;
  } catch (const std::exception &error) { std::cerr << "FAIL " << error.what() << '\n'; return 1; }
}
