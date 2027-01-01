// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include "h264.h"
#include <array>
#include <map>
#include <optional>
#include <span>
#include <vector>
extern "C" {
#include <libavformat/avformat.h>
#include <libavutil/imgutils.h>
#include <libswscale/swscale.h>
}

namespace freej_media {
enum class H264PixelFormat { rgba, bgr0, argb, nv12 };
enum class H264Color { bt709_full_rgb, bt709_limited_yuv };

struct H264Plane {
  std::span<const std::uint8_t> bytes;
  int stride = 0;
};

// A synchronous borrow. The converter reads the planes during prepare() and
// submits its own refcounted NV12 frame, so the caller may reuse them on return.
struct H264Picture {
  H264PixelFormat format;
  H264Color color;
  int width, height;
  std::array<H264Plane, 2> planes;
};

namespace detail {
inline void check_h264(int status, const char *operation) {
  if (status >= 0) return;
  char text[AV_ERROR_MAX_STRING_SIZE]{};
  av_strerror(status, text, sizeof(text));
  throw std::runtime_error(std::string(operation) + ": " + text);
}

template<typename T, void (*Free)(T **)>
struct H264Deleter {
  void operator()(T *value) const { Free(&value); }
};

class H264Converter {
public:
  explicit H264Converter(const AVCodecContext &codec) {
    if (!frame_) throw std::bad_alloc();
    frame_->width = codec.width;
    frame_->height = codec.height;
    frame_->format = AV_PIX_FMT_NV12;
    frame_->color_range = codec.color_range;
    frame_->colorspace = codec.colorspace;
    frame_->color_primaries = codec.color_primaries;
    frame_->color_trc = codec.color_trc;
    frame_->sample_aspect_ratio = codec.sample_aspect_ratio;
    frame_->chroma_location = codec.chroma_sample_location;
    check_h264(av_frame_get_buffer(frame_.get(), 32), "allocate H.264 picture");
  }

  AVFrame &prepare(const H264Picture &picture) {
    const auto [format, color, width, height, planes] = picture;
    if (width != frame_->width || height != frame_->height)
      throw std::invalid_argument("H.264 picture dimensions changed");
    const bool nv12 = format == H264PixelFormat::nv12;
    if (color != (nv12 ? H264Color::bt709_limited_yuv : H264Color::bt709_full_rgb))
      throw std::invalid_argument("H.264 picture has incompatible colour metadata");
    check_h264(av_frame_make_writable(frame_.get()), "prepare H.264 picture");
    if (nv12) {
      copy_plane(0, planes[0], width, height);
      copy_plane(1, planes[1], width, height / 2);
      return *frame_;
    }

    const auto source = format == H264PixelFormat::rgba ? AV_PIX_FMT_RGBA :
        format == H264PixelFormat::argb ? AV_PIX_FMT_ARGB : AV_PIX_FMT_BGR0;
    const int row = av_image_get_linesize(source, width, 0);
    check_h264(row, "validate H.264 source row");
    const auto &plane = planes[0];
    const auto active_end = check_plane(plane, row, height);
    if (!scaler_ || source_ != source) {
      scaler_.reset(sws_getContext(width, height, source, width, height, AV_PIX_FMT_NV12,
          SWS_BICUBIC | SWS_BITEXACT, nullptr, nullptr, nullptr));
      if (!scaler_) throw std::runtime_error("cannot convert RGB to H.264 NV12");
      const auto *matrix = sws_getCoefficients(SWS_CS_ITU709);
      check_h264(sws_setColorspaceDetails(scaler_.get(), matrix, 1, matrix, 0, 0, 1 << 16, 1 << 16),
          "configure limited-range BT.709");
      source_ = source;
    }
    const std::uint8_t *input[4]{plane.bytes.data()};
    int strides[4]{plane.stride};
    // Swscale may read past the plane. Stage tight input in the same pixel
    // format only when its backing allocation has insufficient readable tail.
    constexpr std::size_t padding = AV_INPUT_BUFFER_PADDING_SIZE;
    if (plane.bytes.size() - active_end < padding) {
      const auto size = std::size_t(row) * height;
      padded_.resize(size + padding);
      std::fill_n(padded_.data() + size, padding, 0);
      av_image_copy_plane(padded_.data(), row, input[0], strides[0], row, height);
      input[0] = padded_.data();
      strides[0] = row;
    }
    if (sws_scale(scaler_.get(), input, strides, 0, height, frame_->data, frame_->linesize) != height)
      throw std::runtime_error("incomplete H.264 RGB conversion");
    return *frame_;
  }

private:
  static std::size_t check_plane(const H264Plane &plane, int row, int height) {
    if (plane.stride < row || plane.bytes.size() < std::size_t(row) ||
        (plane.bytes.size() - row) / plane.stride < std::size_t(height - 1))
      throw std::invalid_argument("H.264 picture plane has insufficient stride or storage");
    return std::size_t(height - 1) * plane.stride + row;
  }

  void copy_plane(unsigned index, const H264Plane &plane, int row, int height) {
    check_plane(plane, row, height);
    av_image_copy_plane(frame_->data[index], frame_->linesize[index],
        plane.bytes.data(), plane.stride, row, height);
  }

  std::unique_ptr<AVFrame, H264Deleter<AVFrame, av_frame_free>> frame_{av_frame_alloc()};
  std::unique_ptr<SwsContext, decltype(&sws_freeContext)> scaler_{nullptr, sws_freeContext};
  AVPixelFormat source_ = AV_PIX_FMT_NONE;
  std::vector<std::uint8_t> padded_;
};
}

class H264Writer {
public:
  struct Stats {
    std::int64_t submitted = 0;
    std::int64_t nv12_input_copy_bytes = 0;
    std::int64_t vaapi_uploads = 0;
    std::int64_t vaapi_upload_bytes = 0;
    std::int64_t vaapi_upload_ns = 0;
  };

  explicit H264Writer(const H264Settings &settings)
      : codec_(open_h264(settings)), converter_(*codec_) {
    if (!packet_) throw std::bad_alloc();
  }

  void bind(AVFormatContext &mux) {
    auto *stream = avformat_new_stream(&mux, nullptr);
    if (!stream) throw std::bad_alloc();
    stream->time_base = codec_->time_base;
    stream->avg_frame_rate = codec_->framerate;
    detail::check_h264(avcodec_parameters_from_context(stream->codecpar, codec_.get()),
        "configure H.264 stream");
    mux_ = &mux;
    stream_ = stream;
  }

  const char *name() const { return codec_->codec->name; }
  const Stats &stats() const { return stats_; }
  std::int64_t nominal_duration() const {
    return av_rescale_q(1, av_inv_q(codec_->framerate), codec_->time_base);
  }

  void prepare(const H264Picture &picture) {
    if (prepared_ || drained_) throw std::logic_error("cannot prepare another H.264 picture");
    prepared_ = &converter_.prepare(picture);
    if (picture.format == H264PixelFormat::nv12)
      stats_.nv12_input_copy_bytes += std::int64_t(picture.width) * picture.height * 3 / 2;
  }

  void write(std::int64_t pts, std::int64_t duration) {
    if (!stream_ || !prepared_ || pts == AV_NOPTS_VALUE || duration <= 0 ||
        (last_pts_ && pts <= *last_pts_))
      throw std::invalid_argument("invalid H.264 frame order or duration");
    durations_.emplace(pts, duration);
    prepared_->pts = pts;
    prepared_->duration = duration;
    AVFrame *input = prepared_;
#ifdef FREEJ_H264_VAAPI
    VaapiUpload upload;
    if (codec_->pix_fmt == AV_PIX_FMT_VAAPI) {
      upload = upload_vaapi_frame(*codec_, *prepared_);
      input = upload.frame.get();
      ++stats_.vaapi_uploads;
      stats_.vaapi_upload_bytes += upload.bytes;
      stats_.vaapi_upload_ns += upload.nanoseconds;
    }
#endif
    if (send(input) != AVERROR(EAGAIN))
      throw std::runtime_error("H.264 encoder ended before drain");
    last_pts_ = pts;
    prepared_ = nullptr;
  }

  void finish() {
    if (drained_) return;
    if (!stream_ || prepared_) throw std::logic_error("H.264 writer has an unfinished picture");
    drained_ = true;
    if (send(nullptr) != AVERROR_EOF || !durations_.empty())
      throw std::runtime_error("H.264 encoder did not drain every submitted picture");
#ifdef FREEJ_H264_VAAPI
    std::cerr << "FreeJ H.264 submission: encoder=" << name() << " frames=" << stats_.submitted
              << " vaapi_uploads=" << stats_.vaapi_uploads << " vaapi_upload_bytes="
              << stats_.vaapi_upload_bytes << " vaapi_upload_ns=" << stats_.vaapi_upload_ns << '\n';
#endif
  }

private:
  int send(AVFrame *input) {
    int status = avcodec_send_frame(codec_.get(), input);
    if (status == AVERROR(EAGAIN)) {
      if (receive() != AVERROR(EAGAIN))
        throw std::runtime_error("H.264 encoder ended with input pending");
      status = avcodec_send_frame(codec_.get(), input);
    }
    detail::check_h264(status, input ? "submit H.264 picture" : "drain H.264 encoder");
    if (input) ++stats_.submitted;
    return receive();
  }

  int receive() {
    int status;
    while ((status = avcodec_receive_packet(codec_.get(), packet_.get())) >= 0) {
      auto duration = durations_.find(packet_->pts);
      if (duration == durations_.end())
        throw std::runtime_error("H.264 packet has no matching picture interval");
      packet_->duration = duration->second;
      durations_.erase(duration);
      av_packet_rescale_ts(packet_.get(), codec_->time_base, stream_->time_base);
      packet_->stream_index = stream_->index;
      detail::check_h264(av_interleaved_write_frame(mux_, packet_.get()), "write H.264 packet");
    }
    if (status != AVERROR(EAGAIN) && status != AVERROR_EOF)
      detail::check_h264(status, "receive H.264 packet");
    return status;
  }

  CodecContext codec_;
  detail::H264Converter converter_;
  std::unique_ptr<AVPacket, detail::H264Deleter<AVPacket, av_packet_free>> packet_{av_packet_alloc()};
  AVFormatContext *mux_ = nullptr;
  AVStream *stream_ = nullptr;
  AVFrame *prepared_ = nullptr;
  std::map<std::int64_t, std::int64_t> durations_;
  std::optional<std::int64_t> last_pts_;
  Stats stats_;
  bool drained_ = false;
};
}
