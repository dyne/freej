#ifndef FREEJ_HARDWARE_DECODE_H
#define FREEJ_HARDWARE_DECODE_H

// Private FFmpeg adapter. No handles cross MovieDecoder's CPU interface.
#include <string>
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
  AVPixelFormat format = AV_PIX_FMT_NONE;
  std::string reason = "software-default";
  std::atomic<bool> rejected{false};

  __attribute__((visibility("hidden"))) std::string diagnostic() const {
    return rejected.load(std::memory_order_relaxed) ? "hardware-format-not-offered" : reason;
  }

  __attribute__((visibility("hidden"))) bool prepare(AVCodecContext &context, const AVCodec *codec, const char *device,
               Config config = avcodec_get_hw_config, Create create = av_hwdevice_ctx_create) {
    format = AV_PIX_FMT_NONE;
    for (int i = 0; const auto *candidate = config(codec, i); ++i) {
      if (candidate->device_type != AV_HWDEVICE_TYPE_VAAPI || candidate->pix_fmt != AV_PIX_FMT_VAAPI ||
          !(candidate->methods & AV_CODEC_HW_CONFIG_METHOD_HW_DEVICE_CTX))
        continue;
      AVBufferRef *buffer = nullptr;
      const int status = create(&buffer, AV_HWDEVICE_TYPE_VAAPI, device, nullptr, 0);
      if (status < 0 || !buffer) {
        av_buffer_unref(&buffer);
        reason = "vaapi-device-unavailable:" + std::to_string(status);
        return false;
      }
      context.hw_device_ctx = buffer;
      format = candidate->pix_fmt;
      reason = "awaiting-hardware-frame";
      return true;
    }
    reason = "codec-has-no-vaapi-device-config";
    return false;
  }

  __attribute__((visibility("hidden"))) AVPixelFormat choose(const AVPixelFormat *offered) noexcept {
    if (format != AV_PIX_FMT_NONE)
      for (auto *p = offered; *p != AV_PIX_FMT_NONE; ++p)
        if (*p == format)
          return format;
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
  hardware.reason = "hardware-open-failed";
  return open(*context, codec, nullptr);
}
}
#endif
