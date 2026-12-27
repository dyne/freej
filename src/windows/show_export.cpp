#include "show_export.h"
#include "../preview_sheet.h"
#include <SDL3_image/SDL_image.h>

#include <SDL3/SDL.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
}
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <stdexcept>
#include <system_error>

namespace freej_windows {
namespace {

void require(int code, const char *operation) {
  if (code >= 0) return;
  char reason[AV_ERROR_MAX_STRING_SIZE]{};
  av_strerror(code, reason, sizeof(reason));
  throw std::runtime_error(std::string(operation) + ": " + reason);
}

}

struct ShowWriter::State {
  AVFormatContext *mux = nullptr;
  AVCodecContext *codec = nullptr;
  AVFrame *frame = nullptr;
  AVPacket *packet = nullptr;
  AVStream *stream = nullptr;
  std::filesystem::path pending, temporary, destination;
  bool owns_pending = false;
  std::unique_ptr<freej_preview::Sheet> sheet;

  ~State() {
    av_packet_free(&packet);
    av_frame_free(&frame);
    avcodec_free_context(&codec);
    if (mux) {
      if (mux->pb) avio_closep(&mux->pb);
      avformat_free_context(mux);
    }
    if (owns_pending) {
      std::error_code ignored;
      std::filesystem::remove(temporary, ignored);
      std::filesystem::remove(pending, ignored);
    }
  }

  void encode(AVFrame *input) {
    require(avcodec_send_frame(codec, input), "submit show frame");
    for (;;) {
      const int status = avcodec_receive_packet(codec, packet);
      if (status == AVERROR(EAGAIN) || status == AVERROR_EOF) break;
      require(status, "encode show frame");
      av_packet_rescale_ts(packet, codec->time_base, stream->time_base);
      packet->stream_index = stream->index;
      require(av_interleaved_write_frame(mux, packet), "write show frame");
    }
  }
};

ShowWriter::ShowWriter(const ShowExport &options) : state_(std::make_unique<State>()) {
  auto &out = *state_;
  out.destination = std::filesystem::absolute(options.destination);
  if (std::filesystem::exists(out.destination))
    throw std::runtime_error("show output already exists");
  out.pending = out.destination;
  out.pending += ".freej-part";
  out.temporary = out.pending / (options.preview.empty() ? "show.mkv" : "sheet.png");
  if (!std::filesystem::create_directory(out.pending))
    throw std::runtime_error("show output is already being written");
  out.owns_pending = true;

  if (!options.preview.empty()) {
    out.sheet = std::make_unique<freej_preview::Sheet>(options.preview, options.width, options.height);
    return;
  }
  const auto *encoder = avcodec_find_encoder(AV_CODEC_ID_FFV1);
  if (!encoder) throw std::runtime_error("the bundled FFmpeg has no FFV1 encoder");
  require(avformat_alloc_output_context2(&out.mux, nullptr, "matroska", nullptr), "allocate show container");
  out.codec = avcodec_alloc_context3(encoder);
  out.frame = av_frame_alloc();
  out.packet = av_packet_alloc();
  out.stream = avformat_new_stream(out.mux, nullptr);
  if (!out.codec || !out.frame || !out.packet || !out.stream) throw std::bad_alloc();

  out.codec->width = options.width;
  out.codec->height = options.height;
  out.codec->pix_fmt = AV_PIX_FMT_BGRA;
  out.codec->time_base = {options.fps_den, options.fps_num};
  out.codec->framerate = {options.fps_num, options.fps_den};
  out.codec->thread_count = 1;
  if (out.mux->oformat->flags & AVFMT_GLOBALHEADER) out.codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
  require(avcodec_open2(out.codec, encoder, nullptr), "open FFV1 show encoder");
  out.stream->time_base = out.codec->time_base;
  out.stream->avg_frame_rate = out.codec->framerate;
  require(avcodec_parameters_from_context(out.stream->codecpar, out.codec), "configure show video stream");
  out.frame->width = options.width;
  out.frame->height = options.height;
  out.frame->format = out.codec->pix_fmt;
  require(av_frame_get_buffer(out.frame, 32), "allocate show frame");
  const auto path = out.temporary.u8string();
  require(avio_open(&out.mux->pb, reinterpret_cast<const char *>(path.c_str()), AVIO_FLAG_WRITE),
          "open temporary show output");
  require(avformat_write_header(out.mux, nullptr), "write show header");
}

ShowWriter::~ShowWriter() = default;

void ShowWriter::write(SDL_Surface &canvas, int index) {
  auto &out = *state_;
  if (out.sheet) {
    if (out.sheet->wants(index)) out.sheet->capture(canvas.pixels, canvas.pitch);
    return;
  }
  require(av_frame_make_writable(out.frame), "make show frame writable");
  if (!SDL_ConvertPixels(canvas.w, canvas.h, canvas.format, canvas.pixels, canvas.pitch,
                         SDL_PIXELFORMAT_BGRA32, out.frame->data[0], out.frame->linesize[0]))
    throw std::runtime_error(std::string("convert show frame: ") + SDL_GetError());
  out.frame->pts = index;
  out.frame->duration = 1;
  out.encode(out.frame);
}

void ShowWriter::finish() {
  auto &out = *state_;
  if (out.sheet) {
    auto surface = out.sheet->finish();
    const auto path = out.temporary.u8string();
    if (!IMG_SavePNG(surface.get(), reinterpret_cast<const char *>(path.c_str())))
      throw std::runtime_error(std::string("save preview sheet: ") + SDL_GetError());
  } else {
    out.encode(nullptr);
    require(av_write_trailer(out.mux), "finish show container");
    require(avio_closep(&out.mux->pb), "close show output");
  }
#ifdef _WIN32
  if (!MoveFileW(out.temporary.c_str(), out.destination.c_str()))
    throw std::system_error(GetLastError(), std::system_category(), "publish show output");
#else
  std::filesystem::create_hard_link(out.temporary, out.destination);
#endif
}

}
