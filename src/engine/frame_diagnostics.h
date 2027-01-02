#ifndef FREEJ_FRAME_DIAGNOSTICS_H
#define FREEJ_FRAME_DIAGNOSTICS_H
#include "frame_ledger.h"
#include <atomic>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string_view>
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#undef ERROR
#endif

namespace freej_engine::observation {
inline std::atomic<Ledger *> active{nullptr};
inline std::atomic<Lane> next_lane{1};
inline thread_local Lane thread_lane = 0;
inline thread_local Token parent{};
class Session;
inline Session *session = nullptr;

/// Restores a causal parent on a receiving thread; it never schedules work.
class Binding {
  Token previous_ = parent;
public:
  explicit Binding(Token token) { parent = token; }
  ~Binding() { parent = previous_; }
  Binding(const Binding &) = delete;
};

/// The null observer path reads no clock, allocates nothing and takes no lock.
class Phase {
  Token previous_ = parent;
  Scope scope_;
  static Lane lane(Ledger *ledger) {
    if (ledger && !thread_lane) thread_lane = next_lane.fetch_add(1);
    return thread_lane;
  }
  Phase(Ledger *ledger, Stage stage, FrameWork work)
    : scope_(ledger, stage, lane(ledger), parent, work) {
    if (scope_.token().owner) parent = scope_.token();
  }
public:
  explicit Phase(Stage stage, bool enabled = true) : Phase(stage, {}, enabled) {}
  Phase(Stage stage, FrameWork work, bool enabled = true)
    : Phase(enabled ? active.load() : nullptr, stage, work) {}
  ~Phase() { finish(); }
  Phase(const Phase &) = delete;
  void finish() { scope_.finish(); parent = previous_; }
  Token token() const { return scope_.token(); }
  void count(Counter counter, std::uint64_t value) { scope_.count(counter, value); }
  void payload(std::uint64_t bytes) { scope_.payload(bytes); }
};
template<class Update> inline void live(Update update) {
  if (auto *ledger = active.load()) ledger->live(update);
}
inline void returned() { if (auto *ledger = active.load()) ledger->returned(); }
// Test entry points opt into this factory; production CLI builds never call it.
inline Clock testing_clock() {
  if (const auto *value = std::getenv("FREEJ_TEST_STATS_CLOCK"); value && std::string_view(value) == "step") {
    static std::atomic<std::uint64_t> tick{0};
    return {[](void *state) noexcept { return static_cast<std::atomic<std::uint64_t> *>(state)->fetch_add(1); }, &tick};
  }
  return {};
}

/// Buffered capture is emitted only after the host has settled its workers.
/// CPU spans do not establish device execution, memory or completion times.
inline void emit(Ledger &ledger, FILE *file, int status, const char *renderer, const char *clock_name = "injected",
                 const char *termination = "return") {
  auto number = [&](std::uint64_t value) { std::fprintf(file, "%llu", static_cast<unsigned long long>(value)); };
  auto times = [&](const Times &values) {
    std::fputc('{', file);
    for (unsigned i = 0; i < unsigned(Stage::count); ++i) {
      std::fprintf(file, "%s\"%s\":", i ? "," : "", stage_names[i]); number(values[i]);
    }
    std::fputc('}', file);
  };
  auto counts = [&](const Counts &values) {
    constexpr const char *names[]{"allocations", "bytes", "misses", "calls"};
    std::fputc('{', file);
    for (unsigned i = 0; i < unsigned(Counter::count); ++i) {
      std::fprintf(file, "%s\"%s\":", i ? "," : "", names[i]);
      if (values[i].observed) number(values[i].value); else std::fputs("null", file);
    }
    std::fputs(",\"overflow\":", file);
    const bool overflow = std::any_of(values.begin(), values.end(), [](const auto &c) { return c.overflow; });
    std::fputs(overflow ? "true}" : "false}", file);
  };
  std::fprintf(file, "{\"type\":\"header\",\"version\":1,\"unit\":\"ns\",\"renderer\":\"%s\",\"clock\":\"%s\","
    "\"residual\":\"inclusive-uninstrumented\",\"gradient\":\"construction-only-raster-inclusive\","
    "\"counter_coverage\":\"observed-operations-only\",\"async_writer_source_frame\":null}\n", renderer, clock_name);
  Times total{}; std::uint64_t incomplete = 0, dropped_spans = 0, retained = 0;
  LiveWork backend;
  std::uint64_t fallbacks = 0;
  for (const auto &sample : ledger.samples()) {
    const auto &f = sample.frame;
    std::fputs("{\"type\":\"frame\",\"id\":", file); number(f.id);
    std::fputs(",\"begin_ns\":", file); number(f.begin);
    std::fputs(",\"end_ns\":", file); number(f.end);
    std::fputs(",\"elapsed_ns\":", file); number(f.end - f.begin);
    std::fprintf(file, ",\"setup\":%s,\"terminal\":%s,\"complete\":%s,\"exclusive_ns\":",
      f.setup ? "true" : "false", f.terminal ? "true" : "false", sample.complete ? "true" : "false");
    times(sample.exclusive_ns); std::fputs(",\"inclusive_ns\":", file); times(sample.inclusive_ns);
    std::fputs(",\"counts\":", file); counts(sample.counts);
    std::fputs(",\"dropped_spans\":", file); number(f.dropped_spans);
    const auto &work = sample.live;
    if (work.compositor || work.presenter || work.filters) {
      auto label = [&](const char *key, const char *value) {
        std::fprintf(file, ",\"%s\":", key);
        if (value) std::fprintf(file, "\"%s\"", value); else std::fputs("null", file);
      };
      label("compositor", work.compositor);
      label("presenter", work.presenter);
      label("fallback", work.fallback);
      if (work.present_mode) label("present_mode", work.present_mode);
      if (work.missed_deadlines) {
        std::fputs(",\"missed_deadlines\":", file); number(*work.missed_deadlines);
      }
      if (work.layer >= 0)
        std::fprintf(file, ",\"layer_index\":%d,\"source_size\":[%d,%d],\"placement_size\":[%d,%d]",
                     work.layer, work.sw, work.sh, work.dw, work.dh);
      std::fputs(",\"cpu_filter_calls\":", file); number(work.filters);
      if (work.gpu) {
        std::fputs(",\"upload_bytes\":", file); number(work.upload_bytes);
        std::fputs(",\"upload_calls\":", file); number(work.uploads);
        std::fputs(",\"upload_cache_hits\":", file); number(work.hits);
        std::fputs(",\"draw_passes\":", file); number(work.draws);
        std::fputs(",\"gpu_effect_passes\":", file); number(work.effect_draws);
        std::fputs(",\"host_record_submit_ns\":", file); number(work.submit_ns);
        backend.gpu = true;
        backend.upload_bytes += work.upload_bytes;
        backend.uploads += work.uploads;
        backend.draws += work.draws;
        fallbacks += work.fallback != nullptr;
      }
    }
    std::fprintf(file, ",\"detail_complete\":%s}\n", f.detail_lost ? "false" : "true");
    ++retained; incomplete += !sample.complete; dropped_spans += f.dropped_spans;
    for (unsigned i = 0; i < unsigned(Stage::count); ++i) total[i] += sample.exclusive_ns[i];
  }
  for (const auto &span : ledger.spans()) {
    std::fputs("{\"type\":\"span\",\"id\":", file); number(span.id);
    std::fputs(",\"parent\":", file); number(span.parent);
    std::fputs(",\"frame\":", file); number(span.frame);
    std::fprintf(file, ",\"lane\":%u,\"stage\":\"%s\",\"begin_ns\":", span.lane, stage_names[unsigned(span.stage)]);
    number(span.begin); std::fputs(",\"end_ns\":", file);
    if (span.ended) number(span.end); else std::fputs("null", file);
    std::fputs(",\"end_frame\":", file);
    if (span.ended) number(span.end_frame); else std::fputs("null", file);
    std::fputs(",\"begin_order\":", file); number(span.begin_order);
    std::fputs(",\"end_order\":", file);
    if (span.ended) number(span.end_order); else std::fputs("null", file);
    std::fputs(",\"source_frame\":", file);
    if (span.source_frame) number(*span.source_frame); else std::fputs("null", file);
    if (span.pixel_observer != PixelObserver::none)
      std::fprintf(file, ",\"pixel_observer\":\"%s\"", pixel_observer_names[unsigned(span.pixel_observer)]);
    std::fputs(",\"counts\":", file); counts(span.counts); std::fputs("}\n", file);
  }
  std::fprintf(file, "{\"type\":\"summary\",\"version\":1,\"status\":%d,\"termination\":\"%s\",\"retained_samples\":", status, termination); number(retained);
  std::fputs(",\"incomplete_samples\":", file); number(incomplete);
  std::fputs(",\"dropped_samples\":", file); number(ledger.dropped_frames());
  std::fputs(",\"observed_samples\":", file); number(ledger.sample_count());
  std::fputs(",\"dropped_spans\":", file); number(ledger.dropped_spans());
  std::fputs(",\"dropped_spans_in_retained_samples\":", file); number(dropped_spans);
  std::fputs(",\"exclusive_ns\":", file); times(total);
  std::fputs(",\"gpu_execution_ns\":null,\"gpu_memory_bytes\":null,\"gpu_submit_ns\":null,"
    "\"gpu_completion_ns\":null,\"gpu_sync_ns\":null,\"gpu_transfer_bytes\":null", file);
  const std::string_view route(renderer);
  // These builds cannot submit work to FreeJ's GPU backend. A build with
  // the backend enabled needs observations from that backend itself.
  const char *gpu_count = route == "cpu-fallback-compiled-out" || route == "cpu-fallback-windows-profile" ? "0" : "null";
  if (backend.gpu) {
    std::fputs(",\"backend_scope\":\"retained-live-history\",\"device_timing\":\"unavailable\","
               "\"backend_work\":{\"draw_passes\":", file); number(backend.draws);
    std::fputs(",\"upload_calls\":", file); number(backend.uploads);
    std::fputs(",\"upload_bytes\":", file); number(backend.upload_bytes);
    std::fputs(",\"download_calls\":null,\"download_bytes\":null,\"texture_bytes\":null,\"fallbacks\":", file);
    number(fallbacks); std::fputs("}}\n", file);
  } else {
    std::fprintf(file, ",\"backend_work\":{\"draw_passes\":%s,\"upload_calls\":%s,\"upload_bytes\":%s,"
      "\"download_calls\":%s,\"download_bytes\":%s,\"texture_bytes\":%s,\"fallbacks\":%s}}\n",
      gpu_count, gpu_count, gpu_count, gpu_count, gpu_count, gpu_count, gpu_count);
  }
  if (std::ferror(file) || std::fflush(file)) throw std::runtime_error("cannot write frame diagnostics");
}

class Session {
  FILE *file_ = nullptr;
  Ledger ledger_;
  const char *renderer_;
  const char *clock_name_;
public:
  Session(const std::filesystem::path &path, std::size_t limit, const char *renderer, Clock clock = {})
    : ledger_(limit, limit, clock), renderer_(renderer), clock_name_(clock.read == Clock::steady ? "monotonic-steady" : "injected") {
#ifdef _WIN32
    file_ = _wfopen(path.c_str(), L"wbx");
#else
    file_ = std::fopen(path.c_str(), "wbx");
#endif
    std::error_code error;
    if (!file_ || !std::filesystem::is_regular_file(path, error)) {
      if (file_) { std::fclose(file_); file_ = nullptr; }
      throw std::runtime_error("frame diagnostics require a new writable regular file");
    }
    active = &ledger_;
    session = this;
  }
  ~Session() { active = nullptr; if (session == this) session = nullptr; if (file_) std::fclose(file_); }
  int finish(int status, const char *termination = "return") {
    session = nullptr;
    active = nullptr; ledger_.finish();
    emit(ledger_, file_, status, renderer_, clock_name_, termination);
    auto *file = file_; file_ = nullptr;
    if (std::fclose(file)) throw std::runtime_error("cannot close frame diagnostics");
    return status;
  }
};

/// Preserve legacy immediate-exit routes while sealing an enabled capture.
inline int before_exit(int status, const char *termination) {
  if (session) {
    try { return session->finish(status, termination); }
    catch (const std::exception &error) { std::cerr << "freej: " << error.what() << '\n'; return 1; }
  }
  return status;
}

/// Prefix options use explicit '=' so input filenames cannot become selectors.
/// Files are exclusively created, and selected output aliases are rejected.
inline std::filesystem::path normalized_path(const std::filesystem::path &path) {
#ifdef _WIN32
  const auto native = path.native();
  if (native.starts_with(L"\\\\?\\") || native.starts_with(L"\\\\.\\") ||
      (path.has_root_name() && !path.has_root_directory()))
    throw std::runtime_error("frame diagnostics require ordinary absolute or relative paths");
  for (const auto &part : path) {
    const auto text = part.native();
    if (text != L"." && text != L".." && !text.empty() && (text.back() == L'.' || text.back() == L' '))
      throw std::runtime_error("frame diagnostics paths cannot end components with dots or spaces");
  }
#endif
  return std::filesystem::weakly_canonical(std::filesystem::absolute(path)).lexically_normal();
}
inline bool path_alias(const std::filesystem::path &first, const std::filesystem::path &second) {
  const auto a = normalized_path(first), b = normalized_path(second);
#ifdef _WIN32
  const auto &left = a.native(), &right = b.native();
  if (left.size() > std::size_t(std::numeric_limits<int>::max()) || right.size() > std::size_t(std::numeric_limits<int>::max()))
    throw std::runtime_error("frame diagnostics path is too long");
  return CompareStringOrdinal(left.data(), int(left.size()), right.data(), int(right.size()), TRUE) == CSTR_EQUAL;
#else
  return a == b;
#endif
}
inline void protect_path(const std::filesystem::path &destination, const std::filesystem::path &selected) {
  if (path_alias(destination, selected))
    throw std::runtime_error("frame diagnostics collide with show input or output");
}
/// Explicit show/export selectors shared by the narrow and wide command hosts.
/// Consume values as values, including values which happen to spell an option.
/// The Unix live host supplies its actual getopt grammar separately.
template<typename Char>
void protect_command_paths(int argc, Char **argv, const std::filesystem::path &destination) {
  using View = std::basic_string_view<Char>;
  const auto equal = [](View value, const char *ascii) {
    std::size_t n = 0; for (; ascii[n]; ++n) if (n >= value.size() || value[n] != Char(ascii[n])) return false;
    return n == value.size();
  };
  for (int i = 1; i < argc; ++i) {
    const View option(argv[i]);
    if (equal(option, "--")) break;
    if (equal(option, "-j") || equal(option, "--record-show") || equal(option, "--show") || equal(option, "-o") || equal(option, "--output")) {
      if (i + 1 < argc) protect_path(destination, std::filesystem::path(argv[++i]));
    } else if (equal(option, "--size")) i += std::min(2, argc - i - 1);
    else if (equal(option, "--fps") || equal(option, "--duration") || equal(option, "--frames") ||
             equal(option, "--frame") || equal(option, "--monitor") || equal(option, "--preset") || equal(option, "--gpu")) {
      if (i + 1 < argc) ++i;
    }
  }
}
template<typename Char, typename Run>
int cli(int &argc, Char **argv, Run run, const char *renderer, Clock (*select_clock)() = nullptr,
        void (*protect)(int, Char **, const std::filesystem::path &) = protect_command_paths<Char>) {
  using View = std::basic_string_view<Char>;
  const auto equal = [](View value, const char *ascii) {
    std::size_t n = 0; for (; ascii[n]; ++n) if (n >= value.size() || value[n] != Char(ascii[n])) return false;
    return n == value.size();
  };
  const auto starts = [](View value, const char *ascii) {
    for (std::size_t n = 0; ascii[n]; ++n) if (n >= value.size() || value[n] != Char(ascii[n])) return false;
    return true;
  };
  try {
    std::filesystem::path destination; std::size_t limit = 8192; bool selected = false, limited = false;
    int consumed = 0;
    for (int i = 1; i < argc; ++i) {
      View option(argv[i]);
      if (starts(option, "--frame-stats-limit=")) {
        if (limited) throw std::runtime_error("duplicate --frame-stats-limit");
        limited = true;
        const auto text = option.substr(20); // ASCII digits only, including on Windows.
        std::size_t value = 0;
        if (text.empty()) throw std::runtime_error("frame stats limit requires 1..100000");
        for (auto c : text) {
          if (c < Char('0') || c > Char('9') || value > 100000) throw std::runtime_error("frame stats limit requires 1..100000");
          value = value * 10 + c - Char('0');
        }
        if (!value || value > 100000) throw std::runtime_error("frame stats limit requires 1..100000");
        limit = value;
      } else if (starts(option, "--frame-stats=")) {
        if (selected) throw std::runtime_error("duplicate --frame-stats");
        selected = true; const auto path = option.substr(14);
        if (path.empty() || equal(path, "-")) throw std::runtime_error("frame stats require a separate new file");
        destination = std::basic_string<Char>(path);
      } else if (starts(option, "--frame-stats")) throw std::runtime_error("use --frame-stats=NEW_FILE [--frame-stats-limit=N] before the command");
      else break;
      ++consumed;
    }
    if (!selected) {
      if (limited) throw std::runtime_error("--frame-stats-limit requires --frame-stats");
      return run();
    }
    destination = normalized_path(destination);
    for (int i = consumed + 1; i <= argc; ++i) argv[i - consumed] = argv[i];
    argc -= consumed;
    protect(argc, argv, destination);
    Session session(destination, limit, renderer, select_clock ? select_clock() : Clock{});
    int status;
    try { status = run(); }
    catch (...) { session.finish(1); throw; }
    return session.finish(status);
  } catch (const std::exception &error) {
    std::cerr << "freej: " << error.what() << '\n'; return 1;
  }
}
}
#endif
