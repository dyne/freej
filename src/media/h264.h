// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/error.h>
}

namespace freej_media {
// A registered FFmpeg encoder can still lack a device or a driver. Try each
// with the actual output geometry before writing a container header.
inline constexpr const char *h264_encoders[] = {"h264_qsv", "h264_nvenc", "h264_amf", "libx264"};

inline bool has_registered_h264_encoder() {
  for (auto name : h264_encoders)
    if (avcodec_find_encoder_by_name(name)) return true;
  return false;
}

inline bool valid_h264_dimensions(int width, int height) {
  return width > 0 && height > 0 && width % 2 == 0 && height % 2 == 0;
}

struct CodecContextDeleter {
  void operator()(AVCodecContext *context) const { avcodec_free_context(&context); }
};
using CodecContext = std::unique_ptr<AVCodecContext, CodecContextDeleter>;

struct H264Settings {
  int width, height;
  AVRational fps, time_base;
  bool global_header;
};

namespace detail {
struct H264Selection {
  CodecContext context;
  std::string reasons;
};

inline H264Selection select_h264(const H264Settings &settings, std::string_view choice,
    const std::function<const AVCodec *(const char *)> &lookup,
    const std::function<int(AVCodecContext *, const AVCodec *)> &open) {
  const auto [width, height, fps, time_base, global_header] = settings;
  if (!valid_h264_dimensions(width, height))
    throw std::invalid_argument("H.264 requires positive even dimensions");
  if (fps.num <= 0 || fps.den <= 0 || time_base.num <= 0 || time_base.den <= 0)
    throw std::invalid_argument("H.264 requires a positive cadence and time base");
  if (choice != "auto" && std::find(std::begin(h264_encoders), std::end(h264_encoders), choice) ==
                              std::end(h264_encoders))
    throw std::invalid_argument("invalid FREEJ_H264_ENCODER (" + std::string(choice) + ")");

  std::string reasons;
  auto append_reason = [&](const char *name, const char *reason) {
    if (!reasons.empty()) reasons += "; ";
    reasons += std::string(name) + ": " + reason;
  };
  for (auto name : h264_encoders) {
    if (choice != "auto" && choice != name) continue;
    const auto *encoder = lookup(name);
    if (!encoder) {
      append_reason(name, "encoder unavailable");
      continue;
    }
    CodecContext codec(avcodec_alloc_context3(encoder));
    if (!codec) throw std::bad_alloc();
    codec->width = width;
    codec->height = height;
    codec->time_base = time_base;
    codec->framerate = fps;
    codec->sample_aspect_ratio = {1, 1};
    codec->pix_fmt = AV_PIX_FMT_NV12;
    codec->color_range = AVCOL_RANGE_MPEG;
    codec->colorspace = AVCOL_SPC_BT709;
    codec->color_primaries = AVCOL_PRI_BT709;
    codec->color_trc = AVCOL_TRC_BT709;
    codec->max_b_frames = 0;
    codec->gop_size = 60;
    codec->bit_rate = std::clamp(width * double(height) * av_q2d(fps) / 5, 1000000.0, 80000000.0);
    if (global_header) codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    const int status = open(codec.get(), encoder);
    if (status >= 0) return {std::move(codec), std::move(reasons)};
    char reason[AV_ERROR_MAX_STRING_SIZE]{};
    av_strerror(status, reason, sizeof(reason));
    append_reason(name, reason);
  }
  throw std::runtime_error("cannot open H.264 encoder (" + std::string(choice) + "): " + reasons +
      ". Try the reference preset");
}
}

inline CodecContext open_h264(const H264Settings &settings) {
  const auto *env = std::getenv("FREEJ_H264_ENCODER");
  auto selected = detail::select_h264(settings, env && *env ? env : "auto",
      avcodec_find_encoder_by_name,
      [](auto *context, auto *encoder) { return avcodec_open2(context, encoder, nullptr); });
  if (!selected.reasons.empty())
    std::cerr << "FreeJ H.264 encoder attempts: " << selected.reasons << '\n';
  std::cerr << "FreeJ video encoder=" << selected.context->codec->name << '\n';
  return std::move(selected.context);
}
}
