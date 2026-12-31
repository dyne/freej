// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
extern "C" {
#include <libavcodec/avcodec.h>
}

namespace freej_media {
// A registered FFmpeg encoder can still lack a device or a driver. Try each
// with the actual output geometry before writing a container header.
inline constexpr const char *h264_encoders[] = {"h264_qsv", "h264_nvenc", "h264_amf", "libx264"};

inline const char *first_h264_encoder() {
  for (auto name : h264_encoders)
    if (avcodec_find_encoder_by_name(name)) return name;
  return nullptr;
}

inline AVCodecContext *open_h264(int width, int height, AVRational fps, AVRational time_base,
                                bool global_header) {
  if (width % 2 || height % 2) throw std::invalid_argument("H.264 requires even dimensions");
  const auto *env = std::getenv("FREEJ_H264_ENCODER");
  const std::string choice = env && *env ? env : "auto";
  for (auto name : h264_encoders) {
    if (choice != "auto" && choice != name) continue;
    const auto *encoder = avcodec_find_encoder_by_name(name);
    if (!encoder) continue;
    auto destroy = [](AVCodecContext *ctx) { avcodec_free_context(&ctx); };
    std::unique_ptr<AVCodecContext, decltype(destroy)> codec(avcodec_alloc_context3(encoder), destroy);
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
    codec->bit_rate = std::clamp<std::int64_t>(width * double(height) * av_q2d(fps) / 5, 1000000, 80000000);
    if (global_header) codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    if (avcodec_open2(codec.get(), encoder, nullptr) >= 0) {
      std::cerr << "FreeJ video encoder=" << name << '\n';
      return codec.release();
    }
  }
  throw std::runtime_error("cannot open H.264 encoder (" + choice + "). Try the reference preset");
}
}
