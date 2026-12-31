#include "show_export.h"
#include "show_request.h"
#include "media/h264.h"
#ifdef _WIN32
#include "windows/presenter.h"
#endif
#include "preview_sheet.h"
#include "engine/frame_diagnostics.h"
#include <layout_fit.h>
#include <climits>
#include <cmath>
#include <algorithm>
#include <SDL3_image/SDL_image.h>

#include <SDL3/SDL.h>
extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/error.h>
#include <libswscale/swscale.h>
}
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif
#include <stdexcept>
#include <system_error>

namespace freej_show {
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
  std::unique_ptr<SwsContext, decltype(&sws_freeContext)> scaler{nullptr, sws_freeContext};
  std::vector<std::uint8_t> bgra;
  AVPacket *packet = nullptr;
  AVStream *stream = nullptr;
  bool indexed = true;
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
  out.indexed = !options.realtime;
  out.destination = std::filesystem::absolute(options.destination);
  const auto access = check_output(out.destination, OutputAccess::new_file);
  if (access.error == OutputError::exists)
    throw std::runtime_error("show output already exists");
  if (access.error == OutputError::lookup)
    throw std::filesystem::filesystem_error("inspect show output", out.destination, access.cause);
  if (access.error != OutputError::none)
    throw std::runtime_error("expected a new show output in an existing directory");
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
  if (!options.h264 && !encoder) throw std::runtime_error("the bundled FFmpeg has no FFV1 encoder");
  require(avformat_alloc_output_context2(&out.mux, nullptr, "matroska", nullptr), "allocate show container");
  if (options.h264) {
    out.codec = freej_media::open_h264(options.width, options.height, {options.fps_num, options.fps_den},
        {options.fps_den, options.fps_num}, out.mux->oformat->flags & AVFMT_GLOBALHEADER);
    out.bgra.resize(std::size_t(options.width) * options.height * 4);
    out.scaler.reset(sws_getContext(options.width, options.height, AV_PIX_FMT_BGRA,
        options.width, options.height, out.codec->pix_fmt, SWS_BICUBIC, nullptr, nullptr, nullptr));
    if (!out.scaler) throw std::runtime_error("cannot convert BGRA to NV12");
    const auto *matrix = sws_getCoefficients(SWS_CS_ITU709);
    require(sws_setColorspaceDetails(out.scaler.get(), matrix, 1, matrix, 0, 0, 1<<16, 1<<16), "set BT.709");
  } else out.codec = avcodec_alloc_context3(encoder);
  out.frame = av_frame_alloc();
  out.packet = av_packet_alloc();
  out.stream = avformat_new_stream(out.mux, nullptr);
  if (!out.codec || !out.frame || !out.packet || !out.stream) throw std::bad_alloc();

  if (!options.h264) {
    out.codec->width = options.width;
    out.codec->height = options.height;
    out.codec->pix_fmt = AV_PIX_FMT_BGRA;
    out.codec->time_base = options.realtime ? AVRational{1, 1000} : AVRational{options.fps_den, options.fps_num};
    out.codec->framerate = {options.fps_num, options.fps_den};
    out.codec->thread_count = 1;
    if (out.mux->oformat->flags & AVFMT_GLOBALHEADER) out.codec->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    require(avcodec_open2(out.codec, encoder, nullptr), "open FFV1 show encoder");
  }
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
  if (canvas.w != out.frame->width || canvas.h != out.frame->height)
    throw std::runtime_error("recording canvas dimensions changed");
  require(av_frame_make_writable(out.frame), "make show frame writable");
  namespace observation = freej_engine::observation;
  const auto bytes = std::uint64_t(canvas.w) * canvas.h * 4;
  std::optional<std::uint64_t> source_frame;
  if (out.indexed) source_frame = std::uint64_t(index);
  {
    observation::Phase packing(observation::Stage::pack, {source_frame, {}});
    auto *data = out.scaler ? out.bgra.data() : out.frame->data[0];
    const int pitch = out.scaler ? canvas.w * 4 : out.frame->linesize[0];
    if (!SDL_ConvertPixels(canvas.w, canvas.h, canvas.format, canvas.pixels, canvas.pitch,
                           SDL_PIXELFORMAT_BGRA32, data, pitch))
      throw std::runtime_error(std::string("convert show frame: ") + SDL_GetError());
    if (out.scaler && sws_scale(out.scaler.get(), &data, &pitch, 0, canvas.h,
                                out.frame->data, out.frame->linesize) != canvas.h)
      throw std::runtime_error("incomplete H.264 frame conversion");
    packing.payload(bytes);
  }
  out.frame->pts = index;
  out.frame->duration = av_rescale_q(1, av_inv_q(out.codec->framerate), out.codec->time_base);
  observation::Phase writing(observation::Stage::writer, {source_frame, bytes});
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

MonitorMode monitor_mode(std::string_view value) {
  if (value == "off") return MonitorMode::off;
  if (value == "render") return MonitorMode::render;
  if (value == "live") return MonitorMode::live;
  throw std::invalid_argument("--monitor expects off, render or live");
}

Monitor::Monitor(MonitorMode mode, int width, int height, double fps) {
  if (mode == MonitorMode::off) return;
  if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) throw std::runtime_error(SDL_GetError());
  window_ = SDL_CreateWindow("FreeJ render", width, height, SDL_WINDOW_RESIZABLE);
  if (!window_) {
    const std::string message = SDL_GetError();
    SDL_QuitSubSystem(SDL_INIT_VIDEO);
    throw std::runtime_error(message);
  }
#ifdef _WIN32
  try {
    presenter_ = std::make_unique<freej_windows::Presenter>();
    presenter_->open(window_);
  } catch (...) {
    close();
    throw;
  }
#endif
  if (mode == MonitorMode::live) fps_ = fps;
}

Monitor::~Monitor() { close(); }

void Monitor::close() {
  if (!window_) return;
#ifdef _WIN32
  presenter_.reset();
#endif
  SDL_DestroyWindow(window_);
  window_ = nullptr;
  SDL_QuitSubSystem(SDL_INIT_VIDEO);
}

void Monitor::present(SDL_Surface &canvas, std::int64_t index) {
  if (!window_) return;
  using Clock = std::chrono::steady_clock;
  if (!index && fps_) start_ = Clock::now();
  for (;;) {
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (event.type == SDL_EVENT_QUIT || (event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED &&
          event.window.windowID == SDL_GetWindowID(window_))) {
        // Closing the monitor detaches just the display. Finish the file.
        close();
        return;
      }
    }
    if (!fps_ || Clock::now() - start_ >= std::chrono::duration<double>(index / fps_)) break;
    SDL_Delay(1);
  }
#ifdef _WIN32
  presenter_->present(*window_, canvas, std::uint64_t(index));
#else
  present_canvas(*window_, canvas, std::uint64_t(index));
#endif
}

Presentation present_canvas(SDL_Window &window, SDL_Surface &canvas, std::optional<std::uint64_t> source_frame) {
  auto *screen = SDL_GetWindowSurface(&window);
  if (!screen) throw std::runtime_error(SDL_GetError());
  Presentation result{screen->w, screen->h, {0, 0, screen->w, screen->h}};
  auto &destination = result.destination;
  contain_layout_rect(destination, canvas.w, canvas.h);
  namespace observation = freej_engine::observation;
  observation::Phase presenting(observation::Stage::present, {source_frame, {}});
  if (!SDL_ClearSurface(screen, 0, 0, 0, 1)) throw std::runtime_error(SDL_GetError());
  {
    observation::Phase copy(observation::Stage::transfer, {source_frame, {}});
    if (!SDL_BlitSurfaceScaled(&canvas, nullptr, screen, &destination, SDL_SCALEMODE_NEAREST))
      throw std::runtime_error(SDL_GetError());
    copy.payload(std::uint64_t(destination.w) * destination.h * SDL_BYTESPERPIXEL(screen->format));
  }
  if (!SDL_UpdateWindowSurface(&window)) throw std::runtime_error(SDL_GetError());
  presenting.count(observation::Counter::calls, 1);
  return result;
}

LiveRecording::LiveRecording(std::filesystem::path destination)
    : path_(std::filesystem::absolute(destination)) {
  if (path_.extension() != ".mkv" && path_.extension() != ".MKV")
    throw std::invalid_argument("--record-show requires a new .mkv file");
  if (std::filesystem::exists(path_)) throw std::runtime_error("show output already exists");
}

void LiveRecording::capture(SDL_Surface &canvas, double fps) {
  using Clock = std::chrono::steady_clock;
  if (failed_) throw std::runtime_error("live recording previously failed");
  failed_ = true;
  const auto now = Clock::now();
  freej_engine::observation::Phase writing(freej_engine::observation::Stage::writer);
  if (!writer_) {
    ShowExport options;
    options.destination = path_;
    options.width = canvas.w;
    options.height = canvas.h;
    options.fps_num = int(std::round(std::clamp(fps, 1.0, 1000.0) * 1000));
    options.fps_den = 1000;
    options.realtime = true;
    writer_ = std::make_unique<ShowWriter>(options);
    start_ = now;
  }
  const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(now - start_).count();
  if (ms > INT_MAX || last_ == INT_MAX) throw std::runtime_error("live recording timestamp overflow");
  last_ = std::max(last_ + 1, int(ms));
  writer_->write(canvas, last_);
  failed_ = false;
}

void LiveRecording::finish() {
  if (failed_ || !writer_) throw std::runtime_error("no complete live recording to publish");
  writer_->finish();
}

}
