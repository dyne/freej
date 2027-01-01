// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavutil/error.h>
#include <libavutil/hwcontext.h>
#include <libavutil/opt.h>
}

namespace freej_media {
namespace detail {
template<typename T, void (*Free)(T **)>
struct VaapiDeleter {
  void operator()(T *value) const { Free(&value); }
};

inline void check_vaapi(int status, const char *operation) {
  if (status >= 0) return;
  char text[AV_ERROR_MAX_STRING_SIZE]{};
  av_strerror(status, text, sizeof(text));
  throw std::runtime_error(std::string(operation) + ": " + text);
}

inline bool supports_vaapi_format(const AVPixelFormat *formats, AVPixelFormat required) {
  if (!formats) return true; // The frame pool init checks formats the driver did not enumerate.
  for (; *formats != AV_PIX_FMT_NONE; ++formats)
    if (*formats == required) return true;
  return false;
}

inline constexpr int vaapi_async_depth = 2;
inline constexpr int vaapi_surface_count = 6;
}

// Configure one encoder before avcodec_open2. The codec owns the pool and the
// pool retains the device. Each submitted frame keeps its surface alive.
inline void configure_vaapi_frames(AVCodecContext &codec, const char *device_path) {
  if (codec.hw_frames_ctx)
    throw std::logic_error("VA-API surface pool already configured");

  AVBufferRef *created = nullptr;
  const int status = av_hwdevice_ctx_create(&created, AV_HWDEVICE_TYPE_VAAPI, device_path, nullptr, 0);
  using Buffer = std::unique_ptr<AVBufferRef, detail::VaapiDeleter<AVBufferRef, av_buffer_unref>>;
  const Buffer device(created);
  detail::check_vaapi(status, "open VA-API device");
  if (!device) throw std::runtime_error("VA-API device returned no context");

  using Constraints = std::unique_ptr<AVHWFramesConstraints,
      detail::VaapiDeleter<AVHWFramesConstraints, av_hwframe_constraints_free>>;
  const Constraints limits(av_hwdevice_get_hwframe_constraints(device.get(), nullptr));
  if (!limits) throw std::runtime_error("read VA-API surface constraints");
  if (codec.width < limits->min_width || codec.width > limits->max_width ||
      codec.height < limits->min_height || codec.height > limits->max_height ||
      !detail::supports_vaapi_format(limits->valid_hw_formats, AV_PIX_FMT_VAAPI) ||
      !detail::supports_vaapi_format(limits->valid_sw_formats, AV_PIX_FMT_NV12))
    throw std::runtime_error("VA-API device does not support NV12 surfaces at the requested size");

  Buffer pool(av_hwframe_ctx_alloc(device.get()));
  if (!pool) throw std::bad_alloc();
  auto &frames = *reinterpret_cast<AVHWFramesContext *>(pool->data);
  frames.format = AV_PIX_FMT_VAAPI;
  frames.sw_format = AV_PIX_FMT_NV12;
  frames.width = codec.width;
  frames.height = codec.height;
  // VA-API keeps a fixed-size pool when initial_pool_size is positive.
  frames.initial_pool_size = detail::vaapi_surface_count;
  detail::check_vaapi(av_hwframe_ctx_init(pool.get()), "initialise bounded VA-API surface pool");
  detail::check_vaapi(av_opt_set_int(codec.priv_data, "async_depth", detail::vaapi_async_depth, 0),
      "bound VA-API encoder queue");
  codec.max_b_frames = 0;
  codec.pix_fmt = AV_PIX_FMT_VAAPI;
  codec.hw_frames_ctx = pool.release();
}

struct VaapiUpload {
  std::unique_ptr<AVFrame, detail::VaapiDeleter<AVFrame, av_frame_free>> frame;
  std::uint64_t bytes = 0;
  std::uint64_t nanoseconds = 0;
};

namespace detail {
// The two FFmpeg operations can be replaced by a bounded surface provider in
// tests. Production uses the fixed VA-API pool configured on this codec.
inline VaapiUpload upload_vaapi_frame(const AVCodecContext &codec, const AVFrame &source,
    decltype(&av_hwframe_get_buffer) acquire, decltype(&av_hwframe_transfer_data) transfer) {
  if (!codec.hw_frames_ctx || source.format != AV_PIX_FMT_NV12 ||
      source.width != codec.width || source.height != codec.height ||
      source.width <= 0 || source.height <= 0 || source.width % 2 || source.height % 2)
    throw std::invalid_argument("VA-API upload requires matching even-sized NV12 input");
  VaapiUpload upload;
  upload.frame.reset(av_frame_alloc());
  if (!upload.frame) throw std::bad_alloc();
  check_vaapi(acquire(codec.hw_frames_ctx, upload.frame.get(), 0), "acquire bounded VA-API surface");
  check_vaapi(av_frame_copy_props(upload.frame.get(), &source), "copy VA-API frame properties");
  const auto start = std::chrono::steady_clock::now();
  check_vaapi(transfer(upload.frame.get(), &source, 0), "upload VA-API NV12 surface");
  upload.nanoseconds = std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now() - start).count();
  upload.bytes = std::uint64_t(source.width) * source.height * 3 / 2;
  return upload;
}
}

inline VaapiUpload upload_vaapi_frame(const AVCodecContext &codec, const AVFrame &source) {
  return detail::upload_vaapi_frame(codec, source, av_hwframe_get_buffer, av_hwframe_transfer_data);
}
}
