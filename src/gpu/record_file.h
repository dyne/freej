#pragma once
#include "record_sink.h"
#include <chrono>
#include <filesystem>
#include <string>
namespace freej_gpu {
struct RecordingFileOptions {
  std::filesystem::path destination;
  std::string device;
  std::vector<std::filesystem::path> inputs;
#ifdef FREEJ_GPU_TESTING
  std::string test_encoder;
  std::string test_fault;
#endif
};
// Private executable adapter; codec/mux/device handles stay in the worker.
class RecordingFile final:public RecordingBackend {
public:
  explicit RecordingFile(RecordingFileOptions);
  ~RecordingFile();
  bool preflight(const RecordingConfig&) override;
  bool open() override;
  RecordingProgress write(const RecordedFrame&) override;
  RecordingProgress drain() override;
  void close() noexcept override;
  bool publish(const std::function<bool()> &cancelled={});
  void wait_for_progress(std::chrono::milliseconds);
  std::string error() const;
  struct Stats {std::uint64_t frames=0,audio_samples=0,staged_bytes=0,upload_bytes=0,conversion_ns=0,upload_ns=0;};
  Stats stats() const;
#ifdef FREEJ_GPU_TESTING
  bool wait_worker_done_for_test();
#endif
private:
  struct State;
  std::unique_ptr<State> state_;
};
}
