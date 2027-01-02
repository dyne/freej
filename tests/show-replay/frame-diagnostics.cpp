#include "engine/frame_diagnostics.h"
#include <atomic>
#include <cstdlib>
#include <iostream>
#include <new>
#include <string>
#include <thread>

std::atomic<bool> watching{false};
std::atomic<unsigned> allocations{0};
void *operator new(std::size_t size) {
  if (watching) ++allocations;
  if (auto *p = std::malloc(size ? size : 1)) return p;
  throw std::bad_alloc();
}
void operator delete(void *p) noexcept { std::free(p); }
void operator delete(void *p, std::size_t) noexcept { std::free(p); }
using namespace freej_engine::observation;
void require(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
struct Fake {
  std::atomic<std::uint64_t> tick{0};
  Clock clock() { return {[](void *p) noexcept { return static_cast<Fake *>(p)->tick.load(); }, this}; }
};
int main(int argc, char **argv) {
  try {
    require(argc >= 2, "named mode required"); const std::string mode = argv[1];
    if (mode == "disabled") {
      char program[] = "freej", help[] = "--help"; char *args[]{program, help, nullptr}; int count = 2;
      watching = true;
      { Phase callback(Stage::native_callback); Phase nested(Stage::raster); nested.count(Counter::bytes, 10); returned(); }
      const auto status = cli(count, args, [] { return 7; }, "cpu-fallback-test");
      watching = false;
      require(status == 7 && allocations == 0 && active == nullptr, "disabled diagnostics allocate or bind state");
    } else if (mode == "wide") {
      wchar_t program[] = L"freej", option[] = L"--frame-stats-limit=0";
      wchar_t *args[]{program, option, nullptr}; int count = 2;
      require(cli(count, args, [] { return 0; }, "cpu-fallback-test") == 1, "wide malformed options rejected");
      wchar_t stats[] = L"--frame-stats=wide-input.js", selector[] = L"-j", input[] = L"wide-input.js";
      wchar_t *collision[]{program, stats, selector, input, nullptr}; count = 4;
      require(!std::filesystem::exists("wide-input.js"), "wide collision fixture must be absent");
      require(cli(count, collision, [] { return 0; }, "cpu-fallback-test") == 1, "wide input collision rejected");
      require(!std::filesystem::exists("wide-input.js"), "wide collision created an input");
#ifdef _WIN32
      const auto path = std::filesystem::temp_directory_path() /
        (L"freej-diagnostics-\u00e9-" + std::to_wstring(GetCurrentProcessId()) + L".jsonl");
      auto unicode_stats = L"--frame-stats=" + path.wstring();
      wchar_t *unicode[]{program, unicode_stats.data(), nullptr}; count = 2;
      require(!std::filesystem::exists(path), "Unicode capture fixture must be new");
      const auto status = cli(count, unicode, [] { return 9; }, "cpu-fallback-test");
      const bool emitted = std::filesystem::exists(path) && std::filesystem::file_size(path) > 0;
      std::filesystem::remove(path);
      require(status == 9 && count == 1 && emitted, "wide Unicode capture and original status preserved");
#endif
    } else if (mode == "paths") {
      const auto absolute = std::filesystem::absolute("diagnostic-alias.jsonl");
      require(path_alias("diagnostic-alias.jsonl", absolute), "relative/absolute alias");
      require(path_alias("./diagnostic-alias.jsonl", absolute), "dot alias");
      require(path_alias("./nested/../diagnostic-alias.jsonl", absolute), "parent alias");
#ifdef _WIN32
      require(path_alias(L"DIAGNOSTIC-alias.jsonl", absolute), "Windows case alias");
      require(path_alias(L"\u00e9.jsonl", L"\u00c9.jsonl"), "Windows Unicode case alias");
      bool rejected = false;
      try { normalized_path(L"C:drive-relative.jsonl"); } catch (const std::runtime_error &) { rejected = true; }
      require(rejected, "drive-relative diagnostics paths require explicit rejection");
#endif
    } else {
      Fake fake; const bool overflow = mode == "overflow";
      Ledger ledger(overflow ? 1 : 16, overflow ? 2 : 8, fake.clock()); active = &ledger;
      if (mode == "mixed") live([](auto &work) {
        work.gpu = true; work.compositor = "vulkan"; work.presenter = "vulkan";
        work.draws = 2; work.upload_bytes = 256; work.uploads = 1; work.hits = 1;
      });
      fake.tick = 1; returned();
      if (mode == "mixed") live([](auto &work) {
        work.gpu = true; work.compositor = "cpu"; work.presenter = "vulkan";
        work.fallback = "filtered-layout"; work.filters = 1; work.layer = 2;
        work.sw = 640; work.sh = 400; work.dw = 1920; work.dh = 1200;
      });
      {
        Phase callback(Stage::native_callback); fake.tick = 2;
        Phase queue(Stage::queue_wait); const auto token = queue.token();
        std::thread worker([&] {
          Binding binding(token); fake.tick = 3;
          Phase work(Stage::queue_work); fake.tick = 4;
          { Phase filter(Stage::filter); filter.count(Counter::bytes, 64); fake.tick = 7; }
          fake.tick = 8;
        });
        worker.join(); fake.tick = 9;
      }
      fake.tick = 10; returned(); fake.tick = 11; ledger.finish(); active = nullptr;
      if (mode == "failed-write") {
        auto *file = std::fopen("/dev/full", "wb"); require(file, "failed-write fixture unavailable");
        bool rejected = false;
        try { emit(ledger, file, 0, "cpu-fallback-test"); } catch (const std::runtime_error &) { rejected = true; }
        std::fclose(file); require(rejected, "failed buffered writes must be reported");
      } else {
        require(argc == 3 && (mode == "trace" || mode == "mixed" || overflow), "trace destination required");
        auto *file = std::fopen(argv[2], "wb"); require(file, "create trace fixture");
        emit(ledger, file, 0, "cpu-fallback-test"); require(!std::fclose(file), "close trace fixture");
      }
    }
    std::cout << "PASS " << mode << '\n'; return 0;
  } catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
