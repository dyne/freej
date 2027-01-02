#include "engine/frame_ledger.h"
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <numeric>
#include <stdexcept>
#include <string>
#include <thread>

std::atomic<bool> watch_allocations{false};
std::atomic<unsigned> observed_allocations{0};
void *operator new(std::size_t bytes) {
  if (watch_allocations) ++observed_allocations;
  if (void *memory = std::malloc(bytes ? bytes : 1)) return memory;
  throw std::bad_alloc();
}
void operator delete(void *memory) noexcept { std::free(memory); }
void operator delete(void *memory, std::size_t) noexcept { std::free(memory); }

using namespace freej_engine::observation;
namespace {
struct FakeClock {
  std::atomic<std::uint64_t> now{0}, reads{0};
  static std::uint64_t read(void *state) noexcept {
    auto &self = *static_cast<FakeClock *>(state);
    ++self.reads; return self.now.load();
  }
  Clock clock() { return {read, this}; }
  void at(std::uint64_t value) { now = value; }
};
void require(bool condition, const char *message) {
  if (!condition) throw std::runtime_error(message);
}
std::uint64_t time(const Sample &sample, Stage stage) { return sample.exclusive_ns[unsigned(stage)]; }
void reconciles(const Sample &sample) {
  require(std::accumulate(sample.exclusive_ns.begin(), sample.exclusive_ns.end(), std::uint64_t{}) ==
    sample.frame.end - sample.frame.begin, "exclusive elapsed reconciliation");
}
void nested() {
  FakeClock clock; Ledger ledger(16, 4, clock.clock());
  clock.at(2); auto callback = ledger.begin(Stage::native_callback, 1);
  clock.at(3); auto raster = ledger.begin(Stage::raster, 1, callback);
  clock.at(5); auto gradient = ledger.begin(Stage::gradient, 1, raster);
  clock.at(9); ledger.end(gradient);
  clock.at(12); ledger.end(raster);
  clock.at(15); ledger.end(callback);
  clock.at(20); ledger.returned();
  const auto s = ledger.samples().at(0); reconciles(s);
  require(s.complete && time(s, Stage::setup) == 7 && time(s, Stage::native_callback) == 4 &&
    time(s, Stage::raster) == 5 && time(s, Stage::gradient) == 4, "nested exclusive costs");
  require(s.inclusive_ns[unsigned(Stage::native_callback)] == 13 &&
    s.inclusive_ns[unsigned(Stage::raster)] == 9, "inclusive costs labeled separately");
  require(s.inclusive_ns[unsigned(Stage::native_callback)] + s.inclusive_ns[unsigned(Stage::raster)] >
    s.frame.end - s.frame.begin, "negative control: summing inclusive costs double bills");
}
void handoff(bool stopped) {
  FakeClock clock; Ledger ledger(16, 4, clock.clock());
  clock.at(1); ledger.returned();
  clock.at(5); auto callback = ledger.begin(Stage::native_callback, 1);
  clock.at(6); auto queue = ledger.begin(Stage::queue_wait, 1, callback);
  // Joining is a deterministic harness gate, never a production wait.
  std::thread worker([&] {
    clock.at(11); auto work = ledger.begin(Stage::queue_work, 2, queue);
    if (!stopped) {
      clock.at(12); auto filter = ledger.begin(Stage::filter, 2, work);
      clock.at(18); ledger.end(filter);
    }
    clock.at(20); ledger.end(work);
  });
  worker.join();
  clock.at(23); ledger.end(queue);
  clock.at(24); ledger.end(callback);
  clock.at(25); ledger.returned();
  const auto s = ledger.samples().at(1); reconciles(s);
  require(s.complete && time(s, Stage::queue_wait) == 8 &&
    time(s, Stage::queue_work) == (stopped ? 9 : 3) && time(s, Stage::filter) == (stopped ? 0 : 6) &&
    time(s, Stage::native_callback) == 2 && time(s, Stage::js_residual) == 5, "handoff exclusive partition");
  auto spans = ledger.spans();
  require(spans[2].parent == queue.id && spans[2].lane == 2 && spans[2].frame == 1,
    "queue frame, causal parent and receiving thread lane");
  require(s.inclusive_ns[unsigned(Stage::queue_wait)] == 17, "negative control: blocked caller includes worker");
}
void boundaries() {
  FakeClock clock; clock.at(100); Ledger ledger(16, 8, clock.clock());
  clock.at(110); ledger.returned();
  clock.at(117); auto present = ledger.begin(Stage::present, 2);
  clock.at(142); ledger.end(present);
  clock.at(145); auto wait = ledger.begin(Stage::intentional_wait, 2);
  clock.at(155); ledger.end(wait);
  clock.at(160); ledger.returned();
  clock.at(163); ledger.finish(); ledger.finish(); ledger.returned();
  const auto samples = ledger.samples();
  require(samples.size() == 3 && samples[0].frame.setup && !samples[1].frame.setup &&
    samples[2].frame.terminal && !samples[1].frame.terminal, "setup and terminal tail are distinct");
  require(samples[0].frame.id == 0 && samples[1].frame.id == 1 && samples[2].frame.id == 2 &&
    samples[1].frame.begin == 110 && samples[1].frame.end == 160, "actual return to return identity");
  require(time(samples[1], Stage::present) == 25 && time(samples[1], Stage::intentional_wait) == 10 &&
    time(samples[1], Stage::js_residual) == 15 && time(samples[2], Stage::js_residual) == 3,
    "JS before run and blocking present remain in elapsed interval");
  for (const auto &sample : samples) reconciles(sample);
}
void missing() {
  FakeClock clock; Ledger ledger(8, 4, clock.clock());
  clock.at(2); ledger.begin(Stage::queue_wait, 1);
  clock.at(10); ledger.finish();
  auto sample = ledger.samples().at(0); reconciles(sample);
  require(!sample.complete && time(sample, Stage::unobserved) == 10,
    "stopped worker without completion cannot claim observed elapsed work");
}
void crossing() {
  FakeClock clock; Ledger ledger(8, 8, clock.clock());
  clock.at(1); ledger.returned();
  clock.at(2); auto work = ledger.begin(Stage::queue_work, 2);
  clock.at(5); ledger.returned();
  const auto sealed = ledger.samples().at(1);
  require(!sealed.complete && sealed.inclusive_ns[unsigned(Stage::queue_work)] == 3,
    "open span has clipped inclusive coverage in its closed origin sample");
  clock.at(8); ledger.end(work);
  clock.at(10); ledger.returned();
  clock.at(12); ledger.returned();
  clock.at(14); ledger.finish();
  const auto samples = ledger.samples();
  require(samples.size() == 5 && samples[0].complete && samples[3].complete && samples[4].complete,
    "crossing span leaves adjacent valid return intervals intact");
  for (unsigned i : {1u, 2u}) {
    reconciles(samples[i]);
    require(!samples[i].complete && time(samples[i], Stage::unobserved) == samples[i].frame.end - samples[i].frame.begin &&
      samples[i].inclusive_ns[unsigned(Stage::queue_work)] == 3,
      "every interval touched by a late end is unobserved with clipped inclusive cost");
  }
  require(samples[1].inclusive_ns == sealed.inclusive_ns && samples[1].exclusive_ns == sealed.exclusive_ns,
    "late cleanup does not revise an earlier closed sample");
}
void missing_crossings() {
  FakeClock clock; Ledger ledger(8, 8, clock.clock());
  clock.at(1); ledger.returned();
  clock.at(2); ledger.begin(Stage::queue_work, 2);
  clock.at(3); ledger.returned();
  clock.at(5); ledger.returned();
  clock.at(7); ledger.finish();
  const auto samples = ledger.samples();
  require(samples[0].complete && samples.size() == 4 && samples.back().frame.terminal,
    "missing-end fixture includes a valid predecessor and terminal interval");
  for (unsigned i = 1; i < samples.size(); ++i) {
    reconciles(samples[i]);
    require(!samples[i].complete && time(samples[i], Stage::unobserved) == 2,
      "missing end affects every subsequent return interval including terminal tail");
  }
}
void equal_clock() {
  FakeClock clock; Ledger ledger(8, 8, clock.clock());
  auto crossing = ledger.begin(Stage::queue_work, 2);
  ledger.returned(); ledger.end(crossing); ledger.returned(); ledger.returned();
  auto same_frame = ledger.begin(Stage::raster, 1);
  ledger.end(same_frame); ledger.returned(); ledger.finish();
  const auto samples = ledger.samples();
  require(samples.size() == 5 && !samples[0].complete && !samples[1].complete &&
    samples[2].complete && samples[3].complete && samples[4].complete,
    "equal timestamps preserve end-before-return versus end-after-return ordering");
  for (const auto &sample : samples) reconciles(sample);
  Ledger unordered(4, 4, clock.clock());
  auto parent = unordered.begin(Stage::native_callback, 1);
  auto child = unordered.begin(Stage::raster, 1, parent);
  unordered.end(parent); unordered.end(child); unordered.returned(); unordered.finish();
  require(!unordered.samples().at(0).complete && unordered.samples().at(1).complete,
    "same-tick parent end before child end is invalid only in the affected sample");
}
void late_counts() {
  FakeClock clock; Ledger ledger(8, 8, clock.clock());
  auto ended = ledger.begin(Stage::pack, 1);
  ledger.count(ended, Counter::bytes, 7);
  clock.at(1); ledger.end(ended);
  ledger.count(ended, Counter::bytes, 100);
  clock.at(2); ledger.returned();
  const auto sealed = ledger.samples().at(0);
  require(sealed.counts[unsigned(Counter::bytes)].value == 7,
    "ended token cannot accept counts even before its frame returns");
  clock.at(3); auto active = ledger.begin(Stage::pack, 2);
  ledger.count(active, Counter::bytes, 11);
  clock.at(4); ledger.returned();
  ledger.count(ended, Counter::bytes, 100);
  ledger.count(active, Counter::bytes, 100);
  clock.at(5); ledger.end(active);
  clock.at(6); ledger.returned();
  clock.at(7); ledger.finish();
  const auto spans = ledger.spans(); const auto samples = ledger.samples();
  require(spans[0].counts[unsigned(Counter::bytes)].value == 7 && spans[1].counts[unsigned(Counter::bytes)].value == 11,
    "old-frame active or ended tokens cannot mutate closed counts");
  require(samples[0].counts[unsigned(Counter::bytes)].value == sealed.counts[unsigned(Counter::bytes)].value &&
    samples[1].counts[unsigned(Counter::bytes)].value == 11 && !samples[2].counts[unsigned(Counter::bytes)].observed &&
    samples[3].complete, "counts stay in origin sample and adjacent terminal sample remains valid");
}
void sealed() {
  FakeClock clock; Ledger ledger(8, 4, clock.clock());
  clock.at(1); Scope work(&ledger, Stage::queue_work, 2);
  work.count(Counter::bytes, 7);
  clock.at(3); ledger.finish();
  const auto before_span = ledger.spans().at(0); const auto before_sample = ledger.samples().at(0);
  const auto reads = clock.reads.load();
  clock.at(5); ledger.end(work.token()); work.count(Counter::bytes, 100); work.finish();
  ledger.returned(); ledger.finish();
  const auto after_span = ledger.spans().at(0); const auto after_sample = ledger.samples().at(0);
  require(clock.reads == reads && after_span.end == before_span.end && after_span.ended == before_span.ended &&
    after_span.counts[unsigned(Counter::bytes)].value == before_span.counts[unsigned(Counter::bytes)].value,
    "scope cleanup after finish neither clocks nor mutates sealed records");
  require(after_sample.frame.end == before_sample.frame.end && after_sample.exclusive_ns == before_sample.exclusive_ns &&
    after_sample.inclusive_ns == before_sample.inclusive_ns && !after_sample.complete,
    "finished observations remain stable with unfinished scope cleanup");
}
void ambiguous() {
  FakeClock clock; Ledger ledger(8, 4, clock.clock());
  clock.at(2); auto a = ledger.begin(Stage::raster, 1);
  clock.at(4); auto b = ledger.begin(Stage::filter, 2);
  clock.at(7); ledger.end(a);
  clock.at(9); ledger.end(b);
  clock.at(10); ledger.finish();
  auto sample = ledger.samples().at(0); reconciles(sample);
  require(!sample.complete && time(sample, Stage::unobserved) == 3 &&
    time(sample, Stage::raster) == 2 && time(sample, Stage::filter) == 2,
    "unrelated concurrent work is not assigned arbitrary wall ownership");
}
void invalid() {
  FakeClock clock; Ledger ledger(8, 4, clock.clock()), other(1, 1, clock.clock());
  auto foreign = other.begin(Stage::filter, 2);
  clock.at(1); require(!ledger.begin(Stage::raster, 1, foreign).id, "foreign parent rejected");
  clock.at(2); ledger.returned();
  auto old = ledger.begin(Stage::filter, 2);
  clock.at(3); ledger.returned();
  clock.at(4); require(!ledger.begin(Stage::raster, 1, old).id, "stale frame parent rejected");
  ledger.end(old); clock.at(5); ledger.finish();
  for (const auto &sample : ledger.samples()) {
    reconciles(sample); require(!sample.complete, "invalid ownership visible");
  }
}
void overflow() {
  FakeClock clock; Ledger ledger(1, 1, clock.clock());
  auto a = ledger.begin(Stage::raster, 1);
  clock.at(1); auto b = ledger.begin(Stage::gradient, 1, a);
  ledger.payload(b, 128);
  clock.at(2); ledger.end(b); ledger.end(a);
  clock.at(3); ledger.returned();
  clock.at(4); ledger.finish();
  auto sample = ledger.samples().at(0); reconciles(sample);
  require(sample.complete && sample.frame.dropped_spans == 1 && ledger.spans().size() == 1 &&
    time(sample, Stage::raster) == 1 && time(sample, Stage::gradient) == 1 &&
    sample.counts[unsigned(Counter::bytes)].value == 128 && ledger.dropped_frames() == 1, "detail loss preserves timing");
}
void counters() {
  FakeClock clock; Ledger ledger(4, 2, clock.clock());
  { Scope work(&ledger, Stage::pack, 1);
    work.count(Counter::allocations, 0); work.count(Counter::bytes, 128);
    work.count(Counter::bytes, 256); clock.at(4); }
  ledger.finish(); auto sample = ledger.samples().at(0); reconciles(sample);
  require(sample.counts[0].observed && sample.counts[0].value == 0 && sample.counts[1].value == 384 &&
    !sample.counts[2].observed, "observed zero differs from unknown; nested counts are not copied");
  Ledger overflowed(2, 1, clock.clock());
  { Scope work(&overflowed, Stage::pack, 1);
    work.count(Counter::bytes, std::numeric_limits<std::uint64_t>::max());
    work.count(Counter::bytes, 1); }
  overflowed.finish();
  require(overflowed.samples().at(0).counts[1].overflow &&
    overflowed.samples().at(0).counts[1].value == std::numeric_limits<std::uint64_t>::max(),
    "counter overflow saturates visibly instead of wrapping");
}
void stages() {
  FakeClock clock; Ledger ledger(32, 2, clock.clock());
  for (unsigned i = unsigned(Stage::native_callback); i < unsigned(Stage::count); ++i) {
    auto span = ledger.begin(Stage(i), 1);
    clock.at(i - unsigned(Stage::native_callback) + 1); ledger.end(span);
  }
  ledger.finish(); const auto sample = ledger.samples().at(0); reconciles(sample);
  for (unsigned i = unsigned(Stage::native_callback); i < unsigned(Stage::count); ++i)
    require(sample.exclusive_ns[i] == 1, "every work/wait/unknown category retains its own interval");
  require(sample.complete && sample.frame.end == unsigned(Stage::count) - unsigned(Stage::native_callback),
    "explicit unknown coverage reconciles without implying a missing record");
}
void backwards() {
  FakeClock clock; clock.at(10); Ledger ledger(2, 2, clock.clock());
  clock.at(9); auto a = ledger.begin(Stage::pack, 1);
  clock.at(12); ledger.end(a); ledger.finish();
  auto sample = ledger.samples().at(0); reconciles(sample);
  require(!sample.complete && sample.frame.invalid == 1 && time(sample, Stage::unobserved) == 2,
    "nonmonotonic input cannot underflow or claim complete accounting");
}
void disabled() {
  observed_allocations = 0; watch_allocations = true;
  { Scope a(nullptr, Stage::raster, 1); a.count(Counter::bytes, 100); a.finish(); }
  watch_allocations = false;
  require(observed_allocations == 0, "disabled scopes allocate nothing");
  FakeClock clock; Ledger enabled(2, 1, clock.clock());
  const auto before = clock.reads.load();
  { Scope a(nullptr, Stage::raster, 1); }
  require(clock.reads == before, "disabled scope does not use a nearby enabled observer");
  { Scope a(&enabled, Stage::raster, 1); }
  require(clock.reads == before + 2, "positive control: enabled scope reads both boundaries");
}
}
int main(int argc, char **argv) {
  try {
    require(argc == 2, "one named case required");
    const std::string name = argv[1];
    if (name == "nested") nested();
    else if (name == "handoff") handoff(false);
    else if (name == "stopped") handoff(true);
    else if (name == "boundaries") boundaries();
    else if (name == "missing") missing();
    else if (name == "crossing") crossing();
    else if (name == "missing-crossings") missing_crossings();
    else if (name == "equal-clock") equal_clock();
    else if (name == "late-counts") late_counts();
    else if (name == "sealed") sealed();
    else if (name == "ambiguous") ambiguous();
    else if (name == "invalid") invalid();
    else if (name == "overflow") overflow();
    else if (name == "counters") counters();
    else if (name == "stages") stages();
    else if (name == "backwards") backwards();
    else if (name == "disabled") disabled();
    else throw std::runtime_error("unknown case");
    std::cout << "PASS " << name << '\n'; return 0;
  } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
