#ifndef FREEJ_HARDWARE_DECODE_H
#define FREEJ_HARDWARE_DECODE_H

// Private FFmpeg adapter. No handles cross MovieDecoder's CPU interface.
#include "decode_policy.h"
#include <atomic>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/hwcontext.h>
#include <libavutil/pixdesc.h>
}

namespace freej_media {
struct HardwareDecode {
  __attribute__((visibility("hidden"))) HardwareDecode() = default;
  __attribute__((visibility("hidden"))) ~HardwareDecode() = default;
  using Config = const AVCodecHWConfig *(*)(const AVCodec *, int);
  using Create = int (*)(AVBufferRef **, AVHWDeviceType, const char *, AVDictionary *, int);
  MovieDecoder::DecodeReport report;
  AVPixelFormat format = AV_PIX_FMT_NONE;
  std::string reason = "software-default";
  std::atomic<bool> rejected{false};

  __attribute__((visibility("hidden"))) std::string diagnostic() const {
    return rejected.load(std::memory_order_relaxed) ? "hardware-format-not-offered" : reason;
  }

  __attribute__((visibility("hidden"))) bool prepare(AVCodecContext &context, const AVCodec *codec,
               DecodeBackend backend, const char *device,
               Config config = avcodec_get_hw_config, Create create = av_hwdevice_ctx_create) {
    const bool vaapi = backend == DecodeBackend::vaapi;
    const auto type = vaapi ? AV_HWDEVICE_TYPE_VAAPI : AV_HWDEVICE_TYPE_D3D11VA;
    const auto pixel_format = vaapi ? AV_PIX_FMT_VAAPI : AV_PIX_FMT_D3D11;
    const std::string backend_name = decode_backend_name(backend);
    format = AV_PIX_FMT_NONE;
    rejected.store(false, std::memory_order_relaxed);
    for (int i = 0; const auto *candidate = config(codec, i); ++i) {
      if (candidate->device_type != type || candidate->pix_fmt != pixel_format ||
          !(candidate->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX))
        continue;
      AVBufferRef *buffer = nullptr;
      const int status = create(&buffer, type, device, nullptr, 0);
      if (status < 0 || !buffer) {
        av_buffer_unref(&buffer);
        reason = backend_name + "-device-unavailable:" + std::to_string(status < 0 ? status : AVERROR(EINVAL));
        return false;
      }
      context.hw_device_ctx = buffer;
      format = candidate->pix_fmt;
      reason = "awaiting-hardware-frame";
      return true;
    }
    reason = "codec-has-no-" + backend_name + "-device-config";
    return false;
  }

  __attribute__((visibility("hidden"))) AVPixelFormat choose(const AVPixelFormat *offered) noexcept {
    if (format != AV_PIX_FMT_NONE)
      for (auto *p = offered; *p != AV_PIX_FMT_NONE; ++p)
        if (*p == format) {
          rejected.store(false, std::memory_order_relaxed);
          return format;
        }
    rejected.store(true, std::memory_order_relaxed);
    for (auto *p = offered; *p != AV_PIX_FMT_NONE; ++p) {
      const auto *description = av_pix_fmt_desc_get(*p);
      if (description && !(description->flags & AV_PIX_FMT_FLAG_HWACCEL))
        return *p;
    }
    return AV_PIX_FMT_NONE;
  }
  __attribute__((visibility("hidden"))) static AVPixelFormat get_format(AVCodecContext *context, const AVPixelFormat *offered) noexcept {
    return static_cast<HardwareDecode *>(context->opaque)->choose(offered);
  }

  // The actual frame controls staging, including a software frame offered
  // after a device was opened. Seek preroll goes through this same accounting.
  __attribute__((visibility("hidden"))) int stage(const AVFrame &source, AVFrame &staged, const AVFrame *&view) {
    view = &source;
    const auto *description = av_pix_fmt_desc_get(static_cast<AVPixelFormat>(source.format));
    report.pixel_format = description ? description->name : "unknown";
    report.hardware = description && (description->flags & AV_PIX_FMT_FLAG_HWACCEL);
    report.device = "software";
    if (!report.hardware) {
      report.reason = diagnostic();
      if (report.reason == "awaiting-hardware-frame")
        report.reason = "hardware-negotiation-used-software";
      return 0;
    }

    report.device = "unknown";
    if (source.hw_frames_ctx) {
      const auto *frames = reinterpret_cast<const AVHWFramesContext *>(source.hw_frames_ctx->data);
      if (frames && frames->device_ctx)
        if (const auto *name = av_hwdevice_get_type_name(frames->device_ctx->type))
          report.device = name;
    }
    av_frame_unref(&staged);
    const int transferred = av_hwframe_transfer_data(&staged, &source, 0);
    if (transferred < 0) {
      report.reason = "hardware-transfer-failed";
      return transferred;
    }
    ++report.staged_frames;
    const int properties = av_frame_copy_props(&staged, &source);
    if (properties < 0) {
      report.reason = "hardware-frame-metadata-failed";
      return properties;
    }
    report.reason = "hardware-staged";
    view = &staged;
    return 0;
  }

  __attribute__((visibility("hidden"))) void reset_observation() {
    report.hardware = false;
    report.pixel_format = report.device = "unknown";
    report.reason = diagnostic();
  }
};

// Retry a rejected hardware open on a fresh context before demuxing any packet.
inline __attribute__((visibility("hidden"))) int open_hardware_decoder(
    AVCodecContext **context, const AVCodec *codec, const AVCodecParameters *parameters,
    AVRational time_base, HardwareDecode &hardware,
    int (*open)(AVCodecContext *, const AVCodec *, AVDictionary **) = avcodec_open2) {
  // FFmpeg can clear its owned device reference while unwinding a failed open.
  const bool prepared = (*context)->hw_device_ctx != nullptr;
  int status = open(*context, codec, nullptr);
  if (status >= 0 || !prepared)
    return status;
  avcodec_free_context(context);
  *context = avcodec_alloc_context3(codec);
  if (!*context) return AVERROR(ENOMEM);
  status = avcodec_parameters_to_context(*context, parameters);
  if (status < 0) return status;
  (*context)->pkt_timebase = time_base;
  hardware.format = AV_PIX_FMT_NONE;
  hardware.rejected.store(false, std::memory_order_relaxed);
  hardware.reason = "hardware-open-failed";
  return open(*context, codec, nullptr);
}

inline __attribute__((visibility("hidden"))) int open_video_decoder(
    AVCodecContext **context, const AVCodec *codec, const AVCodecParameters *parameters,
    AVRational time_base, HardwareDecode &hardware, const MovieDecoder::DecodeOptions &options) {
  hardware.report.requested = options.backend != DecodeBackend::software;
  if (!hardware.report.requested)
    return avcodec_open2(*context, codec, nullptr);
  if (options.backend != native_decode_backend()) {
    hardware.reason = "hardware-backend-unavailable";
    return avcodec_open2(*context, codec, nullptr);
  }
  if (hardware.prepare(**context, codec, options.backend, options.device.empty() ? nullptr : options.device.c_str())) {
    (*context)->opaque = &hardware;
    (*context)->get_format = HardwareDecode::get_format;
  }
  return open_hardware_decoder(context, codec, parameters, time_base, hardware);
}
}
#endif
