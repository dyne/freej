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
  bool setup = false, terminal = false;
};
struct Sample {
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
  std::vector<FrameRecord> frames_;
  std::size_t span_count_ = 0, frame_count_ = 0;
  FrameRecord current_{};
  std::uint64_t last_ = 0, dropped_frames_ = 0, sequence_ = 0, dropped_spans_ = 0;
  bool finished_ = false;

  std::uint64_t stamp() {
    const auto now = clock_.read(clock_.state);
    if (now < last_) { ++current_.invalid; return last_; }
    return last_ = now;
  }
  void close(bool terminal) {
    current_.end = stamp();
    current_.terminal = terminal;
    if (frame_count_ < frames_.size()) frames_[frame_count_++] = current_;
    else ++dropped_frames_;
  }
  static void add(Count &count, std::uint64_t value) {
    count.observed = true;
    if (value > std::numeric_limits<std::uint64_t>::max() - count.value) {
      count.value = std::numeric_limits<std::uint64_t>::max(); count.overflow = true;
    } else count.value += value;
  }
  SpanRecord *countable(Token token) {
    if (finished_ || !token.id || token.owner != this || token.id > span_count_) return nullptr;
    auto &span = spans_[token.id - 1];
    return !span.ended && span.frame == current_.id ? &span : nullptr;
  }
public:
  explicit Ledger(std::size_t max_spans, std::size_t max_frames, Clock clock = {})
    : clock_(clock), spans_(max_spans), frames_(max_frames) {
    current_.setup = true;
    current_.begin = stamp();
  }
  Ledger(const Ledger &) = delete;
  Ledger &operator=(const Ledger &) = delete;

  /// Parent/child nesting is explicit, including a blocked caller's queued work.
  /// Independent overlapping lanes remain ambiguous rather than double billed.
  Token begin(Stage stage, Lane lane, Token parent = {}, FrameWork work = {}) {
    std::lock_guard lock(mutex_);
    if (finished_) return {};
    const auto now = stamp();
    if (unsigned(stage) >= unsigned(Stage::count) ||
        (parent.id && (parent.owner != this || parent.id > span_count_ ||
          spans_[parent.id - 1].ended || spans_[parent.id - 1].frame != current_.id))) {
      ++current_.invalid; return {};
    }
    if (span_count_ == spans_.size()) { ++current_.dropped_spans; ++dropped_spans_; return {}; }
    const auto id = ++span_count_;
    spans_[id - 1] = {id, parent.id, current_.id, now, 0, lane, stage, false, {}};
    spans_[id - 1].begin_order = ++sequence_;
    spans_[id - 1].source_frame = work.source_frame;
    spans_[id - 1].pixel_observer = work.pixel_observer;
    if (work.payload_bytes) {
      add(spans_[id - 1].counts[unsigned(Counter::calls)], 1);
      add(spans_[id - 1].counts[unsigned(Counter::bytes)], *work.payload_bytes);
    }
    return {this, id};
  }
  void end(Token token) {
    std::lock_guard lock(mutex_);
    if (finished_ || !token.id || token.owner != this || token.id > span_count_) return;
    auto &span = spans_[token.id - 1];
    if (span.ended) return;
    span.end = stamp(); span.ended = true;
    span.end_frame = current_.id; span.end_order = ++sequence_;
  }
  /// Counts describe observed operations, not global allocator or GPU totals.
  /// No observation remains unknown, including a counter value of zero.
  void count(Token token, Counter which, std::uint64_t value) {
    std::lock_guard lock(mutex_);
    if (unsigned(which) >= unsigned(Counter::count)) return;
    if (auto *span = countable(token)) add(span->counts[unsigned(which)], value);
  }
  void payload(Token token, std::uint64_t bytes) {
    std::lock_guard lock(mutex_);
    if (auto *span = countable(token)) {
      add(span->counts[unsigned(Counter::calls)], 1);
      add(span->counts[unsigned(Counter::bytes)], bytes);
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
    current_ = {}; current_.id = next; current_.begin = now;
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
    std::lock_guard lock(mutex_); return frame_count_ + dropped_frames_;
  }
  std::vector<SpanRecord> spans() const {
    std::lock_guard lock(mutex_); return {spans_.begin(), spans_.begin() + span_count_};
  }
  /// Summarize closed samples after capture. Allocations here belong to the
  /// enabled diagnostic consumer, never the default rendering path.
  std::vector<Sample> samples() const {
    std::lock_guard lock(mutex_);
    std::vector<Sample> result;
    for (std::size_t f = 0; f < frame_count_; ++f) {
      Sample sample; sample.frame = frames_[f];
      auto &frame = sample.frame;
      sample.complete = !frame.invalid && !frame.dropped_spans;
      std::vector<const SpanRecord *> records;
      std::vector<std::uint64_t> boundaries{frame.begin, frame.end};
      for (std::size_t i = 0; i < span_count_; ++i) {
        const auto &span = spans_[i];
        // Frame ownership, rather than timestamp comparisons, includes an
        // open/late span in every affected interval even at equal clock ticks.
        if (span.frame > frame.id || (span.ended && span.end_frame < frame.id)) continue;
        records.push_back(&span);
        if (!span.ended || span.frame != frame.id || span.end_frame != frame.id) sample.complete = false;
        if (span.parent) {
          const auto &parent = spans_[span.parent - 1];
          if (!parent.ended || (span.ended && parent.end_order < span.end_order)) sample.complete = false;
        }
        // An open span is observed only through this closed boundary. Later
        // cleanup cannot revise that partial inclusive extent or its counts.
        const auto begin = std::clamp(span.begin, frame.begin, frame.end);
        const auto end = span.ended ? std::clamp(span.end, frame.begin, frame.end) : frame.end;
        sample.inclusive_ns[unsigned(span.stage)] += end - begin;
        boundaries.push_back(begin); boundaries.push_back(end);
        if (span.frame != frame.id) continue; // Counts belong to their origin sample only.
        for (unsigned c = 0; c < unsigned(Counter::count); ++c) {
          const auto &count = span.counts[c];
          if (count.observed) add(sample.counts[c], count.value);
          sample.counts[c].overflow |= count.overflow;
        }
      }
      if (!sample.complete) {
        sample.exclusive_ns[unsigned(Stage::unobserved)] = frame.end - frame.begin;
      } else {
        std::sort(boundaries.begin(), boundaries.end());
        boundaries.erase(std::unique(boundaries.begin(), boundaries.end()), boundaries.end());
        auto ancestor = [&](std::uint64_t parent, const SpanRecord *child) {
          for (auto id = child->parent; id; id = spans_[id - 1].parent)
            if (id == parent) return true;
          return false;
        };
        for (std::size_t b = 1; b < boundaries.size(); ++b) {
          const auto from = boundaries[b - 1], to = boundaries[b];
          const SpanRecord *leaf = nullptr;
          bool ambiguous = false;
          for (const auto *span : records) {
            if (span->begin > from || span->end < to) continue;
            if (!leaf || ancestor(leaf->id, span)) leaf = span;
            else if (!ancestor(span->id, leaf)) ambiguous = true;
          }
          const auto stage = ambiguous ? Stage::unobserved : leaf ? leaf->stage :
            frame.setup ? Stage::setup : Stage::js_residual;
          sample.exclusive_ns[unsigned(stage)] += to - from;
          if (ambiguous) sample.complete = false;
        }
      }
      result.push_back(sample);
    }
    return result;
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
