#ifndef FREEJ_FRAME_LEDGER_H
#define FREEJ_FRAME_LEDGER_H

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <limits>
#include <mutex>
#include <optional>
#include <vector>

namespace freej_engine::observation {

enum class Stage : unsigned {
  setup, js_residual, native_callback, queue_wait, queue_work, raster, gradient,
  conversion, pack, filter, scale, blend, writer, present, intentional_wait,
  cpu_submit, completion, sync, transfer, unobserved, count
};
inline constexpr const char *stage_names[] = {
  "setup", "js_residual", "native_callback", "queue_wait", "queue_work", "raster", "gradient",
  "conversion", "pack", "filter", "scale", "blend", "writer", "present", "intentional_wait",
  "cpu_submit", "completion", "sync", "transfer", "unobserved"
};
enum class Counter : unsigned { allocations, bytes, misses, calls, count };
struct Count { std::uint64_t value = 0; bool observed = false; bool overflow = false; };
using Counts = std::array<Count, unsigned(Counter::count)>;
using Times = std::array<std::uint64_t, unsigned(Stage::count)>;
using Lane = std::uint32_t;
enum class PixelObserver : unsigned { none, capture, frames, export_file, monitor, recording, trace };
inline constexpr const char *pixel_observer_names[] = {
  "", "capture", "freej_frames", "export", "monitor", "recording", "trace"
};
struct FrameWork {
  std::optional<std::uint64_t> source_frame;
  std::optional<std::uint64_t> payload_bytes;
  PixelObserver pixel_observer = PixelObserver::none;
};

/// A borrowed monotonic nanosecond clock. Its state must outlive the ledger.
struct Clock {
  static std::uint64_t steady(void *) noexcept {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now().time_since_epoch()).count();
  }
  std::uint64_t (*read)(void *) noexcept = steady;
  void *state = nullptr;
};

class Ledger;
/// Copy a token to the receiving thread while its parent operation is alive.
/// The ledger must outlive every token and scope; tokens never own host work.
struct Token {
  Ledger *owner = nullptr;
  std::uint64_t id = 0;
};
struct SpanRecord {
  std::uint64_t id = 0, parent = 0, frame = 0, begin = 0, end = 0;
  Lane lane = 0;
  Stage stage = Stage::unobserved;
  bool ended = false;
  Counts counts{};
  // Logical order disambiguates operations sharing one clock tick. end_frame
  // belongs to the cleanup event, which may occur after the origin return.
  std::uint64_t end_frame = 0, begin_order = 0, end_order = 0;
  std::optional<std::uint64_t> source_frame{};
  PixelObserver pixel_observer = PixelObserver::none;
};
struct FrameRecord {
  std::uint64_t id = 0, begin = 0, end = 0, dropped_spans = 0, invalid = 0;
  bool setup = false, terminal = false, detail_lost = false;
};
/// Live host observations. Names refer only to static backend literals.
struct LiveWork {
  const char *compositor = nullptr, *presenter = nullptr, *fallback = nullptr;
  const char *present_mode = nullptr;
  std::optional<std::uint64_t> missed_deadlines;
  int layer = -1, sw = 0, sh = 0, dw = 0, dh = 0;
  std::uint64_t filters = 0, upload_bytes = 0, uploads = 0, hits = 0, draws = 0, effect_draws = 0, submit_ns = 0;
  bool gpu = false;
};
struct Sample {
  LiveWork live{};
  FrameRecord frame;
  Times exclusive_ns{}, inclusive_ns{};
  Counts counts{};
  bool complete = true;
  // Residual setup/JS includes all uninstrumented work on the causal path.
  // Inclusive spans are evidence, never additional elapsed time.
};

/// Opt-in, bounded capture only: construction allocates the requested storage.
/// No host scheduling, waiting or audio/media clock is controlled here. A frame
/// ends at an actual run return, not at a deadline, enqueue or work start.
class Ledger {
  Clock clock_;
  mutable std::mutex mutex_;
  std::vector<SpanRecord> spans_;
  std::vector<Sample> frames_;
  std::vector<SpanRecord> open_;
  Sample totals_{};
  std::uint64_t next_id_ = 0;
  std::size_t span_count_ = 0, max_frames_;
  FrameRecord current_{};
  std::uint64_t last_ = 0, dropped_frames_ = 0, sequence_ = 0, dropped_spans_ = 0;
  bool finished_ = false;

  std::uint64_t stamp() {
    const auto now = clock_.read(clock_.state);
    if (now < last_) { ++current_.invalid; return last_; }
    // Between events the active set is constant. A single causal chain
    // charges its leaf once, even when it crosses a worker handoff.
    const auto delta = now - last_;
    Stage stage = current_.setup ? Stage::setup : Stage::js_residual;
    std::uint64_t previous = 0;
    bool chain = true;
    for (const auto &span : open_) {
      totals_.inclusive_ns[unsigned(span.stage)] += delta;
      chain &= span.parent == previous;
      previous = span.id;
      stage = span.stage;
    }
    if (!chain && delta) {
      totals_.complete = false;
      stage = Stage::unobserved;
    }
    totals_.exclusive_ns[unsigned(stage)] += delta;
    return last_ = now;
  }
  void close(bool terminal) {
    current_.end = stamp();
    current_.terminal = terminal;
    if (!open_.empty() || current_.invalid) {
      totals_.complete = false;
      totals_.exclusive_ns = {};
      totals_.exclusive_ns[unsigned(Stage::unobserved)] = current_.end - current_.begin;
    }
    current_.detail_lost |= current_.dropped_spans != 0;
    totals_.frame = current_;
    if (frames_.size() < max_frames_) frames_.push_back(totals_);
    else ++dropped_frames_;
  }
  static void add(Count &count, std::uint64_t value) {
    count.observed = true;
    if (value > std::numeric_limits<std::uint64_t>::max() - count.value) {
      count.value = std::numeric_limits<std::uint64_t>::max(); count.overflow = true;
    } else count.value += value;
  }
  auto find(Token token) {
    return std::find_if(open_.begin(), open_.end(), [&](const auto &s) {
      return token.owner == this && token.id == s.id;
    });
  }
  void observe(SpanRecord &span, Counter which, std::uint64_t value) {
    add(totals_.counts[unsigned(which)], value);
    if (span.id <= span_count_) add(spans_[span.id - 1].counts[unsigned(which)], value);
  }
public:
  explicit Ledger(std::size_t max_spans, std::size_t max_frames, Clock clock = {})
    : clock_(clock), spans_(max_spans), max_frames_(max_frames) {
    frames_.reserve(max_frames);
    open_.reserve(256);
    current_.setup = true;
    current_.begin = last_ = clock_.read(clock_.state);
  }
  Ledger(const Ledger &) = delete;
  Ledger &operator=(const Ledger &) = delete;

  template<class Update> void live(Update update) {
    std::lock_guard lock(mutex_);
    if (!finished_) update(totals_.live);
  }

  /// Parent/child nesting is explicit, including a blocked caller's queued work.
  /// Independent overlapping lanes remain ambiguous rather than double billed.
  Token begin(Stage stage, Lane lane, Token parent = {}, FrameWork work = {}) {
    std::lock_guard lock(mutex_);
    if (finished_) return {};
    const auto now = stamp();
    const auto caller = find(parent);
    if (unsigned(stage) >= unsigned(Stage::count) ||
        (parent.id && (caller == open_.end() || caller->frame != current_.id))) {
      ++current_.invalid; return {};
    }
    const auto id = next_id_ + 1;
    if (open_.size() == open_.capacity()) {
      ++current_.invalid; ++current_.dropped_spans; ++dropped_spans_; return {};
    }
    ++next_id_;
    open_.push_back({id, parent.id, current_.id, now, 0, lane, stage, false, {}});
    auto &span = open_.back();
    if (id <= spans_.size()) {
      span.begin_order = ++sequence_;
      span.source_frame = work.source_frame;
      span.pixel_observer = work.pixel_observer;
      spans_[span_count_++] = span;
    } else {
      ++current_.dropped_spans; ++dropped_spans_;
    }
    if (work.payload_bytes) {
      observe(span, Counter::calls, 1);
      observe(span, Counter::bytes, *work.payload_bytes);
    }
    return {this, id};
  }
  void end(Token token) {
    std::lock_guard lock(mutex_);
    auto it = find(token);
    if (finished_ || it == open_.end()) return;
    const auto now = stamp();
    if (it->frame != current_.id || std::any_of(open_.begin(), open_.end(),
        [&](const auto &s) { return s.parent == token.id; })) ++current_.invalid;
    if (token.id <= span_count_) {
      auto &span = spans_[token.id - 1];
      span.end = now; span.ended = true;
      span.end_frame = current_.id; span.end_order = ++sequence_;
    }
    open_.erase(it);
  }
  void count(Token token, Counter which, std::uint64_t value) {
    std::lock_guard lock(mutex_);
    auto it = find(token);
    if (!finished_ && it != open_.end() && it->frame == current_.id && unsigned(which) < unsigned(Counter::count))
      observe(*it, which, value);
  }
  void payload(Token token, std::uint64_t bytes) {
    std::lock_guard lock(mutex_);
    auto it = find(token);
    if (!finished_ && it != open_.end() && it->frame == current_.id) {
      observe(*it, Counter::calls, 1);
      observe(*it, Counter::bytes, bytes);
    }
  }
  /// Call on the script caller at the synchronous run return, after any future
  /// has completed. Calling on the event worker before that handoff is wrong.
  /// The next sample starts at the same actual-return timestamp, including JS
  /// and native callbacks before the next run. Sample zero is first setup.
  void returned() {
    std::lock_guard lock(mutex_);
    if (finished_) return;
    close(false);
    const auto next = current_.id + 1, now = current_.end;
    totals_ = {}; current_ = {}; current_.id = next; current_.begin = now;
    current_.detail_lost = !open_.empty() && open_.back().id > span_count_;
  }
  /// Seal the last post-return tail on completion, cancellation or failure.
  /// A terminal sample is not another rendered frame or another run return.
  void finish() {
    std::lock_guard lock(mutex_);
    if (finished_) return;
    close(true); finished_ = true;
  }
  std::uint64_t dropped_frames() const {
    std::lock_guard lock(mutex_); return dropped_frames_;
  }
  std::uint64_t dropped_spans() const {
    std::lock_guard lock(mutex_); return dropped_spans_;
  }
  std::uint64_t sample_count() const {
    std::lock_guard lock(mutex_); return frames_.size() + dropped_frames_;
  }
  std::vector<SpanRecord> spans() const {
    std::lock_guard lock(mutex_); return {spans_.begin(), spans_.begin() + span_count_};
  }
  /// Summarize closed samples after capture. Allocations here belong to the
  /// enabled diagnostic consumer, never the default rendering path.
  std::vector<Sample> samples() const {
    std::lock_guard lock(mutex_);
    return frames_;
  }
};

/// A null ledger does not read a clock, lock, allocate, or bind thread state.
/// Scope nesting is explicit so a token can cross a worker queue safely.
class Scope {
  Token token_;
public:
  Scope(Ledger *ledger, Stage stage, Lane lane, Token parent = {}, FrameWork work = {})
    : token_(ledger ? ledger->begin(stage, lane, parent, work) : Token{}) {}
  ~Scope() { finish(); }
  Scope(const Scope &) = delete;
  Scope &operator=(const Scope &) = delete;
  Token token() const { return token_; }
  void count(Counter which, std::uint64_t value) {
    if (token_.owner) token_.owner->count(token_, which, value);
  }
  void payload(std::uint64_t bytes) { if (token_.owner) token_.owner->payload(token_, bytes); }
  void finish() {
    if (token_.owner) token_.owner->end(token_);
    token_ = {};
  }
};

}
#endif
