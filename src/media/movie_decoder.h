#ifndef FREEJ_MOVIE_DECODER_H
#define FREEJ_MOVIE_DECODER_H

#include <cstdint>
#include <memory>
#include <string>
#include <vector>
#include "decode_interop.h"

namespace freej_media {
struct Nv12;
enum class DecodeBackend { software, vaapi, d3d11va };
enum class DecodeUse { reference, live, interactive };

class MovieDecoder {
public:
  enum class Result { video, audio, again, end, error };
  struct DecodeOptions {
    __attribute__((visibility("hidden"))) DecodeOptions() = default;
    __attribute__((visibility("hidden"))) ~DecodeOptions() = default;
    DecodeBackend backend = DecodeBackend::software;
    bool direct_import = false; // Private request; rejected before input/device work.
    std::string device; // Empty selects FFmpeg's default device.
  };
  struct DecodeReport {
    __attribute__((visibility("hidden"))) DecodeReport() = default;
    __attribute__((visibility("hidden"))) ~DecodeReport() = default;
    bool requested = false;
    bool hardware = false; // True only after receiving an actual hardware frame.
    std::string pixel_format = "unknown";
    std::string device = "unknown";
    std::string reason = "software-default";
    std::uint64_t staged_frames = 0;
    std::uint64_t imported_frames = 0;
    const char *import_reason = decode_import_reason;
  };

  struct Frame {
    std::vector<std::uint32_t> pixels;
    std::vector<float> samples;
    std::shared_ptr<const Nv12> planes;
    std::int64_t timestamp = 0; // Microseconds on the common media timeline.
  };

  MovieDecoder();
  ~MovieDecoder();
  bool open(const char *path);
  __attribute__((visibility("hidden"))) bool open(const char *path, const DecodeOptions &options);
  __attribute__((visibility("hidden"))) DecodeReport decode_report() const;
  __attribute__((visibility("hidden"))) void set_plane_output(bool enabled);
  bool seek(std::int64_t timestamp);
  Result next(Frame &frame);
  const std::string &last_error() const { return last_error_; }
  int width() const;
  int height() const;
  double frame_rate() const;
  int channels() const;
  int sample_rate() const;
  int output_sample_rate() const;
  void set_output_sample_rate(int rate);
  std::int64_t duration() const;

private:
  struct State;
  std::string last_error_;
  std::unique_ptr<State> state_;
};

}

#endif
