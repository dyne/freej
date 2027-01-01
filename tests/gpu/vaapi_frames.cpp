// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/vaapi.h"
#include <algorithm>
#include <array>
#include <iostream>
#include <string_view>

namespace {
using freej_media::VaapiUpload;
using Frame = decltype(VaapiUpload::frame);

struct TestPool {
  int acquisitions = 0;
  int held = 0;
  int transfers = 0;
  bool reject_upload = false;
};

int acquire(AVBufferRef *buffer, AVFrame *frame, int) {
  auto &pool = *reinterpret_cast<TestPool *>(buffer->data);
  ++pool.acquisitions;
  if (pool.held == freej_media::detail::vaapi_surface_count) return AVERROR(ENOMEM);
  frame->width = 16;
  frame->height = 8;
  frame->format = AV_PIX_FMT_NV12;
  if (const int status = av_frame_get_buffer(frame, 32); status < 0) return status;
  frame->buf[1] = av_buffer_create(buffer->data, sizeof(TestPool), [](void *, std::uint8_t *data) {
    --reinterpret_cast<TestPool *>(data)->held;
  }, nullptr, 0);
  if (!frame->buf[1]) return AVERROR(ENOMEM);
  ++pool.held;
  return 0;
}

int transfer(AVFrame *destination, const AVFrame *source, int) {
  auto &pool = *reinterpret_cast<TestPool *>(destination->buf[1]->data);
  if (pool.reject_upload) return AVERROR(EIO);
  ++pool.transfers;
  return av_frame_copy(destination, source);
}

void require(bool condition, const char *reason) {
  if (!condition) throw std::runtime_error(reason);
}

void expect_rejection(auto operation, const char *message) {
  try {
    operation();
  } catch (const std::exception &error) {
    if (std::string_view(error.what()).starts_with(message)) return;
    throw;
  }
  throw std::runtime_error(std::string("expected rejection: ") + message);
}
}

int main() try {
  TestPool pool;
  std::unique_ptr<AVCodecContext, freej_media::detail::VaapiDeleter<AVCodecContext, avcodec_free_context>>
      codec(avcodec_alloc_context3(nullptr));
  Frame nv12(av_frame_alloc());
  require(codec && nv12, "allocate surface fixture");
  codec->width = nv12->width = 16;
  codec->height = nv12->height = 8;
  codec->hw_frames_ctx = av_buffer_create(reinterpret_cast<std::uint8_t *>(&pool), sizeof(pool),
      [](void *, std::uint8_t *) {}, nullptr, 0);
  require(codec->hw_frames_ctx, "allocate provider reference");
  nv12->format = AV_PIX_FMT_NV12;
  nv12->pts = 1001;
  nv12->duration = 1001;
  nv12->colorspace = AVCOL_SPC_BT709;
  nv12->color_range = AVCOL_RANGE_MPEG;
  require(av_frame_get_buffer(nv12.get(), 32) == 0, "allocate padded source");
  for (int line = 0; line < nv12->height; ++line)
    std::fill_n(nv12->data[0] + line * nv12->linesize[0], nv12->width, 33 + line);
  for (int line = 0; line < nv12->height / 2; ++line)
    std::fill_n(nv12->data[1] + line * nv12->linesize[1], nv12->width, 166 + line);

  auto upload = [&] { return freej_media::detail::upload_vaapi_frame(*codec, *nv12, acquire, transfer); };
  nv12->format = AV_PIX_FMT_D3D11;
  expect_rejection(upload, "VA-API upload requires matching even-sized NV12 input");
  nv12->format = AV_PIX_FMT_P010;
  expect_rejection(upload, "VA-API upload requires matching even-sized NV12 input");
  nv12->format = AV_PIX_FMT_NV12;
  --nv12->width;
  expect_rejection(upload, "VA-API upload requires matching even-sized NV12 input");
  ++nv12->width;
  require(pool.acquisitions == 0 && pool.transfers == 0,
      "foreign format or incompatible geometry acquired an encoder surface");
  constexpr int capacity = freej_media::detail::vaapi_surface_count;
  std::array<VaapiUpload, capacity> frames;
  for (auto &entry : frames) {
    entry = upload();
    const auto &picture = *entry.frame;
    require(picture.pts == 1001 && picture.duration == 1001 && picture.colorspace == AVCOL_SPC_BT709 &&
        picture.color_range == AVCOL_RANGE_MPEG, "uploaded properties changed");
    require(entry.bytes == 192 && picture.data[0][7 * picture.linesize[0] + 15] == 40 &&
        picture.data[1][3 * picture.linesize[1] + 15] == 169, "NV12 upload or active byte count changed");
  }
  require(pool.held == capacity && pool.transfers == pool.held, "fixture did not fill pool");
  expect_rejection(upload, "acquire bounded VA-API surface");
  Frame delayed(av_frame_clone(frames.back().frame.get()));
  require(bool(delayed), "retain delayed encoder reference");
  frames.back().frame.reset();
  expect_rejection(upload, "acquire bounded VA-API surface");
  delayed.reset();
  require(pool.held == capacity - 1, "delayed release did not recycle slot");

  pool.reject_upload = true;
  expect_rejection(upload, "upload VA-API NV12 surface");
  require(pool.held == capacity - 1 && pool.transfers == capacity,
      "failed upload retained a surface or counted a transfer");
  pool.reject_upload = false;
  frames.back() = upload();
  require(pool.transfers == capacity + 1, "recycled slot did not transfer");
  for (auto &entry : frames) entry.frame.reset();
  require(pool.held == 0, "surface reference survived teardown");
  std::cout << "Bounded software surface provider: exhaustion, delayed release, upload failure and cleanup passed\n";
  return 0;
} catch (const std::exception &error) {
  std::cerr << error.what() << '\n';
  return 1;
}
