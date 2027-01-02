#include "playback.h"
#include "presenter.h"
#ifdef FREEJ_GPU_SHOW
#include "../gpu/show_live.h"
#endif
#include "../engine/frame_diagnostics.h"
#include "../engine/show_tick.h"
#include "../engine/vector_diagnostics.h"
#include "movie_decoder.h"
#include "../media/decode_policy.h"
#include "../media/nv12.h"
#include "mixer.h"
#include "mix.h"
#include <plugger.h>
#include <SDL3_image/SDL_image.h>
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <cmath>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <stdexcept>
#include "show_host.h"
#include "../show_request.h"
#include "../show_observation.h"
#include <numeric>
extern "C" {
#include <libavutil/mathematics.h>
}
#include "../image_analysis_js.h"
#include "artwork.h"
#include <frei0r_freej.h>
#include <js/Initialization.h>
#include <js/Interrupt.h>
#include <atomic>
#include <future>
#include <mutex>
#include <set>
#include <thread>

namespace freej_windows {
namespace {
using Decoder = freej_media::MovieDecoder;
using Clock = std::chrono::steady_clock;
constexpr std::int64_t million = 1000000;
void check(bool success, const char *what) {
  if (!success) throw std::runtime_error(std::string(what) + ": " + SDL_GetError());
}
#ifdef FREEJ_GPU_SHOW
bool allows_software_framebuffer() {
  const auto *hint = SDL_GetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION);
  return !hint || !*hint || !SDL_strcmp(hint,"0") ||
      !SDL_strcasecmp(hint,"false") || !SDL_strcasecmp(hint,"software");
}
#endif
template<class T, auto Destroy> using Handle = std::unique_ptr<T, decltype(Destroy)>;
std::int64_t elapsed(Clock::time_point from) {
  return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-from).count();
}
#ifdef FREEJ_PLAYBACK_TESTING
// Deterministic integration fixture, independent of both Audio::played and
// the statistics clock. It records injected ticks, never measured cadence.
struct PacingProbe {
  bool enabled = false;
  LiveStep::Tick now{}, work{10000000};
  unsigned step = 0, waits = 0, reads = 0, sleeps = 0, calls = 0;
  std::ofstream trace;
  PacingProbe() {
    const auto *clock = SDL_getenv("FREEJ_TEST_PACING_CLOCK");
    enabled = clock && std::strcmp(clock, "step") == 0;
    if (!enabled) return;
    if (const auto *value = SDL_getenv("FREEJ_TEST_PACING_WORK_NS")) {
      const auto count = std::stoll(value);
      if (count < 0 || count > 1000000000) throw std::runtime_error("invalid injected pacing work");
      work = LiveStep::Tick(count);
    }
    if (const auto *path = SDL_getenv("FREEJ_TEST_PACING_TRACE")) {
      trace.open(std::filesystem::u8path(path));
      if (!trace) throw std::runtime_error("cannot open injected pacing trace");
      trace << "{\"type\":\"header\",\"clock\":\"injected\"}\n";
    }
  }
  void released() {
    if (trace) trace << "{\"type\":\"release\",\"step\":" << ++step << ",\"clock_ns\":" << now.count()
                     << ",\"waits\":" << waits << ",\"injected_work_ns\":" << work.count() << "}\n";
    waits = 0;
  }
  struct Call {
    PacingProbe &probe;
    unsigned reads, sleeps, id;
    const char *kind;
    Call(PacingProbe &owner, bool output, double seconds)
      : probe(owner), reads(owner.reads), sleeps(owner.sleeps), id(++owner.calls),
        kind(output ? "export" : seconds == 0 ? "single" : "positive") {}
    ~Call() {
      if (probe.trace) probe.trace << "{\"type\":\"call\",\"id\":" << id << ",\"kind\":\"" << kind
        << "\",\"clock_ns\":" << probe.now.count() << ",\"reads\":" << probe.reads - reads
        << ",\"sleeps\":" << probe.sleeps - sleeps << "}\n";
    }
  };
};
PacingProbe &pacing_probe() { static thread_local PacingProbe probe; return probe; }
#endif
LiveStep::Tick pacing_now() {
#ifdef FREEJ_PLAYBACK_TESTING
  if (auto &probe = pacing_probe(); probe.enabled) { ++probe.reads; return probe.now; }
#endif
  return std::chrono::duration_cast<LiveStep::Tick>(Clock::now().time_since_epoch());
}
void pacing_sleep(LiveStep::Tick) {
#ifdef FREEJ_PLAYBACK_TESTING
  if (auto &probe = pacing_probe(); probe.enabled) {
    probe.now += std::chrono::milliseconds(1); ++probe.waits; ++probe.sleeps; return;
  }
#endif
  // The policy bounds a request to <=1ms. Round its final sub-ms remainder up
  // rather than spinning. SDL's normal sleep does not alter timer policy.
  SDL_Delay(1);
}

// Optional diagnostic taps contain the actual selected pictures and PCM handed
// to SDL, not a second decoder or simulated playback clock.
struct Capture {
  std::ofstream trace, pcm, frames;
  explicit Capture(const Decoder &decoder) {
    if (const auto *path = SDL_getenv("FREEJ_PLAYBACK_CAPTURE")) {
      const auto prefix = std::filesystem::path(std::u8string(reinterpret_cast<const char8_t *>(path)));
      auto csv = prefix, audio = prefix, rgba = prefix;
      trace.open(csv += ".csv");
      pcm.open(audio += ".f32", std::ios::binary);
      frames.open(rgba += ".rgba", std::ios::binary);
      if (!trace || !pcm || !frames) throw std::runtime_error("cannot open playback diagnostic capture");
      auto metadata = prefix;
      std::ofstream info(metadata += ".json");
      if (!info) throw std::runtime_error("cannot open playback capture metadata");
      info << "{\"width\":" << decoder.width() << ",\"height\":" << decoder.height()
           << ",\"pixel_format\":\"RGBA8\",\"sample_rate\":" << decoder.output_sample_rate()
           << ",\"channels\":" << decoder.channels() << ",\"audio_format\":\"float32-native\"}\n";
      trace << "clock_us,base_us,second_us,queued_bytes,submitted_samples,base_pixel,second_pixel,window_width,window_height,content_x,content_y,content_width,content_height\n";
    }
  }
};

// Balance our own subsystem references without tearing down the host app's SDL.
struct Subsystem {
  SDL_InitFlags flags = 0;
  void start(SDL_InitFlags requested, const char *operation) {
    check(SDL_InitSubSystem(requested), operation);
    flags = requested;
  }
  ~Subsystem() { if (flags) SDL_QuitSubSystem(flags); }
};

struct Audio {
  Subsystem audio;
  Handle<SDL_AudioStream, SDL_DestroyAudioStream> stream{nullptr, SDL_DestroyAudioStream};
  SDL_AudioDeviceID device = 0;
  int channels = 0, rate = 0;
  std::int64_t submitted = 0, last_clock = 0;
  Clock::time_point drained_at = Clock::now();
  bool was_drained = false, started = false, flushed = false;
  Capture &capture;
  explicit Audio(Decoder &decoder, Capture &tap) : capture(tap) {
    channels = decoder.channels(); rate = decoder.output_sample_rate();
    if (!channels || !rate) return;
    audio.start(SDL_INIT_AUDIO, "initialize primary audio device");
    const SDL_AudioSpec spec{SDL_AUDIO_F32, channels, rate};
    stream.reset(SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr));
    check(bool(stream), "open primary audio device");
    device = SDL_GetAudioStreamDevice(stream.get());
    check(device != 0, "identify primary audio device");
    std::cerr << "freej: primary audio " << rate << " Hz, " << channels << " channels ("
              << SDL_GetCurrentAudioDriver() << ")\n";
  }
  int queued() const {
    if (!stream) return 0;
    const int bytes = SDL_GetAudioStreamQueued(stream.get());
    check(bytes >= 0, "read primary audio queue");
    return bytes;
  }
  std::int64_t ahead() const { return stream ? std::int64_t(queued())*million/(channels*4LL*rate) : 0; }
  void write(const float *samples, int count) {
    check(SDL_PutAudioStreamData(stream.get(), samples, count*channels*int(sizeof(float))), "queue primary audio");
    submitted += count;
    if (capture.pcm) capture.pcm.write(reinterpret_cast<const char *>(samples), count*channels*sizeof(float));
  }
  // Keep at most half a second in SDL, including timestamp gaps. Retain the
  // unsubmitted part of just one decoded audio frame in Source.
  bool put(Decoder::Frame &frame, std::size_t &offset) {
    if (!stream) return true;
    int room = std::max(0, rate/2-queued()/(channels*int(sizeof(float))));
    auto begin = std::max<std::int64_t>(0, std::llround(double(frame.timestamp)*rate/million));
    // Matroska commonly rounds packet PTS to milliseconds. Preserve contiguous
    // samples across that rounding instead of inserting/dropping tiny blocks.
    if (!offset && std::abs(begin-submitted) <= rate/500) {
      begin = submitted;
      frame.timestamp = std::llround(double(begin)*million/rate);
    }
    if (submitted < begin && room) {
      const int count = int(std::min<std::int64_t>(room, begin-submitted));
      std::vector<float> silence(std::size_t(count)*channels);
      write(silence.data(), count); room -= count;
    }
    if (submitted < begin) return false;
    offset = std::max(offset, std::size_t(std::min<std::int64_t>(submitted-begin, frame.samples.size()/channels))*channels);
    const int count = std::min<std::size_t>(room, (frame.samples.size()-offset)/channels);
    if (count) { write(frame.samples.data()+offset, count); offset += std::size_t(count)*channels; }
    return offset == frame.samples.size();
  }
  void start() {
    if (stream && !started) {
      check(SDL_ResumeAudioStreamDevice(stream.get()), "start primary sound"); started = true;
    }
  }
  void finish() {
    if (stream && !flushed) { check(SDL_FlushAudioStream(stream.get()), "drain primary sound"); flushed = true; }
  }
  std::int64_t played() {
    const int bytes = queued();
    const std::int64_t sample_clock = (submitted-bytes/(channels*4LL))*million/rate;
    // Preserve continuity on early audio EOF or a timestamp gap. Audio remains
    // master while queued; a drained device anchors the monotonic continuation.
    if (!bytes) {
      if (!was_drained) { last_clock = std::max(last_clock, sample_clock); drained_at = Clock::now(); }
      was_drained = true;
      return last_clock+elapsed(drained_at);
    }
    if (was_drained) last_clock += elapsed(drained_at);
    was_drained = false;
    last_clock = std::max(last_clock, sample_clock);
    return last_clock;
  }
};

struct Source {
  Decoder decoder;
  std::string name;
  std::deque<Decoder::Frame> pictures;
  Decoder::Frame current, pending;
  std::size_t audio_offset = 0;
  bool has_audio = false, ended = false;
  std::int64_t last_end = 0;
  std::size_t picture_limit = 64;
  std::string decode_diagnostic;
  explicit Source(const std::string &path, freej_media::DecodeUse use) : name(path) {
    const auto options=freej_media::decode_options(use);
    if (!decoder.open(path.c_str(), options))
      throw std::runtime_error("open movie '"+path+"': "+decoder.last_error());
    decoder.set_plane_output(options.backend!=freej_media::DecodeBackend::software);
    if (decoder.width() <= 0 || decoder.height() <= 0) throw std::runtime_error("movie has no video: "+path);
    picture_limit = std::clamp<std::size_t>(64*1024*1024/
      (std::size_t(decoder.width())*decoder.height()*4), 2, 64);
  }
  static void materialize(Decoder::Frame &frame) {
    if (!frame.planes) return;
    frame.pixels=frame.planes->rgb();
    frame.planes.reset();
  }
  bool has_picture() const {return current.planes || !current.pixels.empty();}
  void pump(std::int64_t time, Audio *audio) {
    // Like VideoLayer::feed, always yield after a fixed amount of decode work.
    // A separate hard picture cap bounds pathological/interleaved input.
    for (int work = 0; work < 32 && !ended; ++work) {
      if (has_audio) {
        if (!audio->put(pending, audio_offset)) return;
        has_audio = false; pending = {}; audio_offset = 0;
      }
      if (pictures.size() >= picture_limit) return;
      if (!pictures.empty() && pictures.back().timestamp > time+250000 &&
          (!audio || !audio->stream || audio->ahead() >= 250000)) return;
      Decoder::Frame frame;
      const auto result = decoder.next(frame);
      if (result == Decoder::Result::video || result == Decoder::Result::error) {
        const auto report = decoder.decode_report();
        if (report.requested) {
          const auto diagnostic = report.pixel_format + ":" + report.device + ":" + report.reason;
          if (diagnostic != decode_diagnostic) {
            SDL_Log("Movie decode: format=%s hardware=%d device=%s staged=%llu reason=%s",
                    report.pixel_format.c_str(), report.hardware, report.device.c_str(),
                    static_cast<unsigned long long>(report.staged_frames), report.reason.c_str());
            decode_diagnostic = diagnostic;
          }
        }
      }
      switch (result) {
      case Decoder::Result::video:
        // The existing queue cap assumes four bytes per visible pixel. A
        // deeply cropped coded surface can exceed that even in NV12.
        if (frame.planes && frame.planes->y.size()+frame.planes->uv.size() >
            std::size_t(decoder.width())*decoder.height()*4) materialize(frame);
        last_end = frame.timestamp+std::int64_t(million/std::max(1.0,decoder.frame_rate()));
        pictures.push_back(std::move(frame)); break;
      case Decoder::Result::audio:
        if (audio && audio->stream) { pending = std::move(frame); has_audio = true; }
        break;
      case Decoder::Result::again: return;
      case Decoder::Result::end: ended = true; if (audio) audio->finish(); return;
      case Decoder::Result::error: throw std::runtime_error("decode movie '"+name+"': "+decoder.last_error());
      }
    }
  }
  void select(std::int64_t time) {
    // Consume all late frames, presenting the newest picture due on this clock.
    while (!pictures.empty() && pictures.front().timestamp <= time) {
      current = std::move(pictures.front()); pictures.pop_front();
    }
  }
  freej_mixer::Frame cpu_picture() {
    materialize(current);
    return {current.pixels.data(), decoder.width(), decoder.height(), decoder.width()*4};
  }
  freej_mixer::Draw draw(int width, int height, Uint8 opacity) {
    return {cpu_picture(),{0,0,width,height},LayoutFit::contain,opacity};
  }
};
#ifdef FREEJ_PLAYBACK_TESTING
void test_controls(MixControls &controls, std::int64_t clock) {
  for (auto layer : {MixLayer::second, MixLayer::overlay}) {
    const bool second = layer == MixLayer::second;
    if (const auto *opacity = SDL_getenv(second ? "FREEJ_TEST_SECOND_OPACITY" : "FREEJ_TEST_OVERLAY_OPACITY"))
      if (!controls.opacity(layer, std::stod(opacity)/255)) throw std::runtime_error("invalid test opacity");
    if (const auto *visible = SDL_getenv(second ? "FREEJ_TEST_SECOND_VISIBLE" : "FREEJ_TEST_OVERLAY_VISIBLE"))
      controls.visible(layer, std::string(visible) != "0");
    if (const auto *effect = SDL_getenv(second ? "FREEJ_TEST_SECOND_NEG" : "FREEJ_TEST_OVERLAY_NEG"))
      controls.effect(layer, std::string(effect) == "1" ? MixEffect::negative : MixEffect::none);
  }
  if (SDL_getenv("FREEJ_TEST_MIX_SEQUENCE")) {
    const auto phase = clock/200000;
    controls.opacity(MixLayer::second, phase == 0 ? 0 : phase == 1 ? 128.0/255 : 1);
    controls.visible(MixLayer::overlay, phase != 3);
    controls.effect(MixLayer::second, phase >= 4 ? MixEffect::negative : MixEffect::none);
  }
}
#endif
}

int play(const std::string &base_path, const std::string &second_path, const std::string &overlay_path) {
  struct Cleanup { ~Cleanup() { SDL_Quit(); } } cleanup;
  try {
    Source base(base_path, freej_media::DecodeUse::interactive);
    std::unique_ptr<Source> second;
    if (!second_path.empty()) second = std::make_unique<Source>(second_path, freej_media::DecodeUse::interactive);
    check(SDL_Init(SDL_INIT_VIDEO), "initialize SDL video");
    freej_mixer::Surface overlay{nullptr, SDL_DestroySurface};
    if (!overlay_path.empty()) {
      freej_mixer::Surface loaded{IMG_Load(overlay_path.c_str()), SDL_DestroySurface};
      if (!loaded) throw std::runtime_error("load PNG '"+overlay_path+"': "+SDL_GetError());
      overlay.reset(SDL_ConvertSurface(loaded.get(), freej_mixer::pixel_format()));
      check(bool(overlay), "convert PNG pixels");
    }
    Capture capture(base.decoder);
    Audio audio(base.decoder, capture);
    Handle<SDL_Window, SDL_DestroyWindow> window{
      SDL_CreateWindow("FreeJ", base.decoder.width(), base.decoder.height(),
                       SDL_WINDOW_RESIZABLE | SDL_WINDOW_HIGH_PIXEL_DENSITY), SDL_DestroyWindow};
    check(bool(window), "create playback window");
    Presenter presenter;
    presenter.open(window.get());
    const bool allow_planes=!second && !overlay && !capture.trace.is_open() && presenter.supports_nv12();
    freej_mixer::Surface surface{nullptr, SDL_DestroySurface};
    freej_mixer::Renderer mixer;
    MixControls controls;
#ifdef FREEJ_PLAYBACK_TESTING
    // Exercise the actual registry/instances/pipeline in the executable tests.
    Plugger test_registry;
    for (auto layer : {MixLayer::base, MixLayer::second, MixLayer::overlay}) {
      const std::string prefix = layer == MixLayer::base ? "FREEJ_TEST_BASE_" :
        layer == MixLayer::second ? "FREEJ_TEST_SECOND_" : "FREEJ_TEST_OVERLAY_";
      if (const auto *id = SDL_getenv((prefix+"FILTER").c_str())) {
        auto filter = test_registry.create_filter(id);
        if (const auto *setting = SDL_getenv((prefix+"PARAMETER").c_str())) {
          double value = std::stod(setting);
          check(filter->set_parameter_value(1, &value), "set filter parameter");
        }
        controls.add_filter(layer, std::move(filter));
      }
    }
#endif
    std::vector<std::uint8_t> captured_pixels;
    bool running = true, started = false;
    auto origin = Clock::now();
    auto progress_at = origin;
    std::int64_t clock = 0, previous_clock = 0, last_capture = -10000;
#ifdef FREEJ_PLAYBACK_TESTING
    // Sends the real SDL quit event only in test-enabled builds.
    const char *quit_setting = SDL_getenv("FREEJ_TEST_QUIT_MS");
    const auto quit_ms = quit_setting ? std::stoll(quit_setting) : -1;
    const char *remove_setting = SDL_getenv("FREEJ_TEST_AUDIO_REMOVE");
    const char *resize_setting = SDL_getenv("FREEJ_TEST_RESIZE");
    bool removed = false, resized = false;
#endif
    while (running) {
      SDL_Event event;
#ifdef FREEJ_PLAYBACK_TESTING
      if (quit_ms >= 0 && elapsed(origin)/1000 >= quit_ms) {
        SDL_Event quit{}; quit.type = SDL_EVENT_QUIT;
        check(SDL_PushEvent(&quit), "inject test quit event");
      }
      if (remove_setting && !removed && elapsed(origin) >= 100000) {
        SDL_Event removal{}; removal.type = SDL_EVENT_AUDIO_DEVICE_REMOVED;
        removal.adevice.which = std::string(remove_setting) == "primary" ? audio.device : audio.device ^ 0x100;
        check(SDL_PushEvent(&removal), "inject test audio device removal"); removed = true;
      }
      if (resize_setting && !resized && elapsed(origin) >= 100000) {
        const std::string size(resize_setting);
        const auto separator = size.find('x');
        if (separator == std::string::npos) throw std::runtime_error("invalid test resize");
        check(SDL_SetWindowSize(window.get(), std::stoi(size.substr(0,separator)),
          std::stoi(size.substr(separator+1))), "resize playback window");
        resized = true;
      }
#endif
      while (SDL_PollEvent(&event)) {
        if (event.type == SDL_EVENT_QUIT || event.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) running = false;
        if (event.type == SDL_EVENT_AUDIO_DEVICE_REMOVED && !event.adevice.recording &&
            audio.device && event.adevice.which == audio.device)
          throw std::runtime_error("primary audio device was removed during playback");
      }
      if (!running) { std::cerr << "freej: playback cancelled by window close\n"; break; }
      base.pump(clock, &audio);
      if (second) second->pump(clock, nullptr);
      if (!started && (base.ended || !audio.stream || audio.ahead() >= 250000 ||
                       base.pictures.size() >= base.picture_limit)) {
        audio.start(); origin = Clock::now(); started = true;
      }
      if (started) clock = audio.stream ? audio.played() : elapsed(origin);
      if (clock > previous_clock) progress_at = Clock::now();
      if (elapsed(progress_at) > 5000000) throw std::runtime_error("primary playback clock stalled for five seconds");
      previous_clock = clock;
      base.select(clock); if (second) second->select(clock);
#ifdef FREEJ_PLAYBACK_TESTING
      test_controls(controls, clock);
#endif
      const bool native=allow_planes && controls.plain_base() && presenter.present_nv12(base.current.planes);
      if (!native) {
        if (!surface) {
          surface.reset(SDL_CreateSurface(base.decoder.width(),base.decoder.height(),freej_mixer::pixel_format()));
          check(bool(surface),"create composition surface");
        }
        check(SDL_ClearSurface(surface.get(),0,0,0,1), "clear composition surface");
        std::vector<freej_mixer::Draw> draws;
        if (base.has_picture()) draws.push_back(controls.draw(MixLayer::base, base.draw(surface->w,surface->h,255), double(clock)/million));
        if (second && second->has_picture()) {
          auto draw = second->draw(surface->w,surface->h,255);
#ifdef FREEJ_PLAYBACK_TESTING
          if (SDL_getenv("FREEJ_TEST_REFERENCE_PLACEMENT")) {
            draw.destination = {1,1,4,2}; draw.fit = LayoutFit::stretch;
          }
#endif
          draws.push_back(controls.draw(MixLayer::second,draw,double(clock)/million));
        }
        if (overlay) {
          freej_mixer::Draw draw{{overlay->pixels, overlay->w, overlay->h, overlay->pitch},
            {0,0,surface->w,surface->h}, LayoutFit::contain, 255, freej_mixer::Operation::source_alpha};
#ifdef FREEJ_PLAYBACK_TESTING
          if (SDL_getenv("FREEJ_TEST_REFERENCE_PLACEMENT")) {
            draw.destination = {1,1,3,2}; draw.fit = LayoutFit::stretch;
          }
#endif
          draws.push_back(controls.draw(MixLayer::overlay,draw,double(clock)/million));
        }
        if (const auto *error = mixer.render(surface.get(), draws)) throw std::runtime_error(error);
        const auto [width, height, destination] = presenter.present(*window, *surface);
        if (capture.trace && clock-last_capture >= 10000 && started) {
          capture.trace << clock << ',' << (base.current.pixels.empty() ? -1 : base.current.timestamp) << ','
            << (!second || second->current.pixels.empty() ? -1 : second->current.timestamp) << ','
            << audio.queued() << ',' << audio.submitted << ','
            << (base.current.pixels.empty() ? 0 : base.current.pixels[0]) << ','
            << (!second || second->current.pixels.empty() ? 0 : second->current.pixels[0]) << ','
            << width << ',' << height << ',' << destination.x << ',' << destination.y << ','
            << destination.w << ',' << destination.h << '\n';
          captured_pixels.resize(std::size_t(surface->w)*surface->h*4);
          check(SDL_ConvertPixels(surface->w, surface->h, surface->format, surface->pixels,
            surface->pitch, SDL_PIXELFORMAT_RGBA32, captured_pixels.data(), surface->w*4), "capture RGBA frame");
          capture.frames.write(reinterpret_cast<const char *>(captured_pixels.data()),captured_pixels.size());
          last_capture = clock;
      }
      }
      if (base.ended && base.pictures.empty() && clock >= base.last_end && !audio.queued()) {
        std::cerr << "freej: normal EOF; primary sound drained\n"; break;
      }
      SDL_Delay(1);
    }
    return 0;
  } catch (const std::exception &error) {
    std::cerr << "freej: " << error.what() << '\n'; return 1;
  }
}
}

namespace freej_windows {
struct ShowLayer {
  std::unique_ptr<Source> movie;
  freej_mixer::Surface image{nullptr,SDL_DestroySurface};
  std::unique_ptr<Drawing> drawing;
#ifdef WITH_LUNASVG
  std::unique_ptr<SvgArtwork> svg;
#endif
  std::shared_ptr<FilterInstance> generator;
  int width = 0, height = 0;
  freej_engine::FilterChain filters;
  freej_show::Placement placement;
  freej_mixer::Operation operation=freej_mixer::Operation::sdl;
  bool attached=false,started=false,natural_size=false;
  int x = 0, y = 0;
  std::int64_t start_time=0;
};
struct ShowHost::State {
  // Only the JS worker touches pacing; the SDL owner keeps polling while that
  // worker sleeps. It does not own or modify the primary audio/sample clock.
  LiveStep pacing;
  std::vector<std::unique_ptr<ShowLayer>> layers;
  std::size_t frozen_bytes=0;
  std::vector<ShowLayer *> stack;
  std::set<FilterInstance *> attached_filters;
  Plugger registry;
  Subsystem video;
  Handle<SDL_Window,SDL_DestroyWindow> window{nullptr,SDL_DestroyWindow};
  Presenter presenter;
#ifdef FREEJ_GPU_SHOW
  std::unique_ptr<freej_gpu::LiveShow> gpu_show;
#endif
  freej_mixer::Surface canvas{nullptr,SDL_DestroySurface};
  freej_mixer::Renderer mixer;
  std::unique_ptr<Capture> capture;
  std::unique_ptr<Audio> audio;
  ShowLayer *primary=nullptr;
  std::int64_t clock=0;
  Clock::time_point opened=Clock::now();
  std::optional<Clock::time_point> playback_origin;
  bool sized=false, clear=true;
  double fps = 25;
  const ShowExport *output = nullptr;
  FrameSink sink;
  TimelineSink timeline_sink;
  freej_show::ShowObservation pixels;
  bool cancelled = false;
  std::unique_ptr<ShowWriter> writer;
  std::unique_ptr<freej_show::Monitor> monitor;
  std::unique_ptr<freej_show::LiveRecording> recording;
  std::int64_t exported = 0;
  std::int64_t live_frame = 0;
  std::atomic<bool> stopped{false};
  std::mutex queue_mutex,interrupt_mutex;
  std::condition_variable queue_ready;
  std::deque<std::function<void()>> tasks;
  JSContext *interrupt=nullptr;
  std::thread::id event_thread=std::this_thread::get_id();

  void invoke(std::function<void()> work) {
    if (std::this_thread::get_id()==event_thread) { work(); return; }
    freej_engine::observation::Phase waiting(freej_engine::observation::Stage::queue_wait);
    const auto observing = waiting.token();
    auto task=std::make_shared<std::packaged_task<void()>>([this,work=std::move(work),observing] {
      freej_engine::observation::Binding binding(observing);
      freej_engine::observation::Phase working(freej_engine::observation::Stage::queue_work);
      if (stopped) throw ShowCancelled();
      work();
    });
    auto result=task->get_future();
    { std::lock_guard lock(queue_mutex); tasks.push_back([task] { (*task)(); }); }
    queue_ready.notify_one();
    result.get();
  }
  void stop() {
    stopped=true;
    std::lock_guard lock(interrupt_mutex);
    if (interrupt) JS_RequestInterruptCallback(interrupt);
  }
  void events() {
#ifdef FREEJ_PLAYBACK_TESTING
    if (const auto *quit=SDL_getenv("FREEJ_TEST_QUIT_MS")) {
      if (elapsed(opened)/1000>=std::stoll(quit)) {
        SDL_Event event{};event.type=SDL_EVENT_QUIT;SDL_PushEvent(&event);
      }
    }
#endif
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
      if (event.type==SDL_EVENT_QUIT || event.type==SDL_EVENT_WINDOW_CLOSE_REQUESTED) stop();
      if (event.type==SDL_EVENT_AUDIO_DEVICE_REMOVED && !event.adevice.recording && audio &&
          audio->device && event.adevice.which==audio->device)
        throw std::runtime_error("primary audio device was removed during show");
    }
#ifdef FREEJ_GPU_SHOW
    if(gpu_show && !stopped)gpu_show->retry(Clock::now());
#endif
  }
  void size(int width, int height) {
    canvas.reset(SDL_CreateSurface(width, height, freej_mixer::pixel_format()));
    check(bool(canvas), "create show canvas");
    pixels.reset();
#ifdef FREEJ_GPU_SHOW
    if(gpu_show)gpu_show->resize();
#endif
    if (window) check(SDL_SetWindowSize(window.get(), width, height), "size show window");
    check(SDL_ClearSurface(canvas.get(), 0, 0, 0, 1), "initialize show surface");
  }
  ShowLayer *own(std::unique_ptr<ShowLayer> layer) {
    if (!sized && !layer->natural_size) {
      size(layer->width, layer->height);
      sized = true;
    }
    auto *result = layer.get();
    layers.push_back(std::move(layer));
    return result;
  }
  std::vector<freej_mixer::Draw> sample() {
    std::vector<freej_mixer::Draw> draws;
    for (auto *layer : stack) {
      if (!layer->started) continue;
      freej_mixer::Frame frame{};
      if (layer->movie) {
        const auto local=std::max<std::int64_t>(0,clock-layer->start_time);
        layer->movie->pump(local,layer==primary ? audio.get():nullptr);
        layer->movie->select(local);
        if (!layer->movie->has_picture()) continue;
        frame=layer->movie->cpu_picture();
      } else if (layer->image) {
        frame = {layer->image->pixels, layer->image->w, layer->image->h, layer->image->pitch};
      } else if (layer->drawing) {
        frame = layer->drawing->frame();
#ifdef WITH_LUNASVG
      } else if (layer->svg) {
        frame = layer->svg->frame();
#endif
      } else if (layer->generator) {
        auto *pixels = layer->generator->process_frames_at(double(clock - layer->start_time) / million, nullptr, 0);
        if (!pixels) throw std::runtime_error("cannot render frei0r source");
        frame = {pixels, layer->width, layer->height, layer->width * 4};
      }
      if (!frame.pixels) continue;
      std::vector<freej_engine::LiveEffect> effects;
      frame=layer->filters.process(frame,double(clock)/million,&effects);
      const SDL_Rect box = layer->natural_size ? SDL_Rect{layer->x, layer->y, frame.width, frame.height} :
                                                SDL_Rect{0, 0, canvas->w, canvas->h};
      draws.push_back({frame,layer->placement.box.value_or(box),
        layer->placement.fit,layer->placement.opacity,layer->operation,255,std::move(effects)});
    }
    return draws;
  }
  freej_engine::FrameLease observe_pixels(freej_show::PixelObserver observer) {
    return pixels.read(observer,[&] {
      const auto timestamp=std::chrono::microseconds(clock);
#ifdef FREEJ_GPU_SHOW
      if(gpu_show)return gpu_show->observe(*canvas,pixels.index(),timestamp,observer);
#endif
      return freej_show::ObservedPixels{freej_show::copy_show_pixels(*canvas,pixels.index(),timestamp,observer)};
    });
  }
  void render() {
    std::optional<freej_show::Presentation> display;
#ifdef FREEJ_GPU_SHOW
    if(gpu_show) {
      const auto result=gpu_show->render(*canvas,[&] {
        auto draws=sample();
        if(audio)audio->start();
        return draws;
      },clear,capture && capture->trace.is_open(),std::chrono::microseconds(clock));
      if(result==freej_gpu::LiveShow::Display::presented) {
        int width=0,height=0;
        check(SDL_GetWindowSizeInPixels(window.get(),&width,&height),"size Vulkan display");
        SDL_Rect box{0,0,width,height};
        if(width>0 && height>0)contain_layout_rect(box,canvas->w,canvas->h);
        display=freej_show::Presentation{width,height,box};
      } else if(result==freej_gpu::LiveShow::Display::deferred)display=freej_show::Presentation{};
      else gpu_show.reset();
    } else
#endif
    {
      freej_engine::observation::live([](auto &work) { work.compositor="cpu"; });
      if (clear) check(SDL_ClearSurface(canvas.get(),0,0,0,1),"clear show surface");
      const auto draws=sample();
      if (audio) audio->start();
      if (const auto *failure=mixer.render(canvas.get(),draws)) throw std::runtime_error(failure);
    }
    if(timeline_sink) {
      if(!timeline_sink(*canvas,static_cast<int>(exported))) {
        cancelled=true;
        stop();
      }
      return;
    }
    using freej_show::PixelObserver;
    pixels.publish(std::uint64_t(output?exported:live_frame));
    if (sink) {
      if (!sink(observe_pixels(PixelObserver::frames), static_cast<int>(exported))) {
        cancelled = true;
        stop();
      }
      return;
    }
    if (writer) {
      const auto frame=observe_pixels(PixelObserver::export_file);
      const auto view=freej_show::show_pixel_surface(*frame);
      if(monitor->active()) {
        const auto displayed=observe_pixels(PixelObserver::monitor);
        auto display_view=freej_show::show_pixel_surface(*displayed);
        monitor->present(*display_view,exported);
      }
      freej_engine::observation::Phase writing(freej_engine::observation::Stage::writer);
      writer->write(*view, static_cast<int>(exported));
      return;
    }
    freej_engine::observation::Phase presenting(freej_engine::observation::Stage::present,!display);
    if(!display)display=presenter.present(*window,*canvas);
    const auto [width, height, destination] = *display;
    if(recording) {
      const auto frame=observe_pixels(PixelObserver::recording);
      auto view=freej_show::show_pixel_surface(*frame);
      recording->capture(*view,fps);
    }
    if (capture && capture->trace && primary) {
      const auto &picture=primary->movie->current;
      Source *second=nullptr;
      for (auto *layer:stack) if(layer!=primary && layer->movie) {second=layer->movie.get();break;}
      capture->trace << clock << ',' << (picture.pixels.empty() ? -1 : picture.timestamp) << ','
        << (!second || second->current.pixels.empty() ? -1 : second->current.timestamp) << ','
        << audio->queued() << ',' << audio->submitted << ','
        << (picture.pixels.empty() ? 0 : picture.pixels[0]) << ','
        << (!second || second->current.pixels.empty() ? 0 : second->current.pixels[0]) << ','
        << width << ',' << height << ',' << destination.x << ',' << destination.y << ','
        << destination.w << ',' << destination.h << '\n';
      const auto frame=observe_pixels(PixelObserver::trace);
      std::vector<std::uint8_t> rgba;
      freej_show::show_rgba(*frame,rgba,pixels.index(),PixelObserver::trace);
      capture->frames.write(reinterpret_cast<const char *>(rgba.data()),rgba.size());
    }
  }
  void snapshot() {
#ifdef FREEJ_PLAYBACK_TESTING
    if (const auto *path=SDL_getenv("FREEJ_SHOW_CAPTURE")) {
      std::ofstream output(std::filesystem::u8path(path),std::ios::binary|std::ios::app);
      const auto frame=observe_pixels(freej_show::PixelObserver::capture);
      std::vector<std::uint8_t> rgba;
      freej_show::show_rgba(*frame,rgba,pixels.index(),freej_show::PixelObserver::capture);
      output.write(reinterpret_cast<const char *>(rgba.data()),rgba.size());
      check(bool(output),"write show capture");
    }
#endif
  }
};
ShowHost::ShowHost(LivePacing mode):state_(std::make_unique<State>()) { state_->pacing = LiveStep(mode); }
ShowHost::~ShowHost()=default;
void ShowHost::begin_script() {
#ifdef FREEJ_PLAYBACK_TESTING
  // Create the trace even when export correctly performs no pacing operation.
  (void)pacing_probe();
#endif
  if (!state_->output) state_->pacing.enter(pacing_now());
}
void ShowHost::end_script() { state_->pacing.reset(); }
void ShowHost::released() {
  if (!state_->output && !state_->stopped) {
    const auto skipped=state_->pacing.released(pacing_now());
    if (state_->pacing.uses_deadlines())
      freej_engine::observation::live([&](auto &work) { work.missed_deadlines=skipped; });
#ifdef FREEJ_PLAYBACK_TESTING
    if (auto &probe = pacing_probe(); probe.enabled) probe.released();
#endif
  }
}
bool ShowHost::stopped() const { return state_->stopped; }
void ShowHost::interrupt_target(JSContext *cx) { std::lock_guard lock(state_->interrupt_mutex);state_->interrupt=cx; }
void ShowHost::quit() { state_->stop(); }
ShowLayer *ShowHost::load(bool image,const std::string &file) {
  ShowLayer *result=nullptr;
  state_->invoke([&] {
    auto layer=std::make_unique<ShowLayer>();
    if (image) {
      freej_mixer::Surface loaded{IMG_Load(file.c_str()),SDL_DestroySurface};
      check(bool(loaded),("open image '"+file+"'").c_str());
      layer->image.reset(SDL_ConvertSurface(loaded.get(),freej_mixer::pixel_format()));
      check(bool(layer->image),"convert show image");
      layer->width=layer->image->w;layer->height=layer->image->h;
      layer->operation=freej_mixer::Operation::source_alpha;
    } else {
      layer->movie=std::make_unique<Source>(file,state_->output ? freej_media::DecodeUse::reference : freej_media::DecodeUse::live);
      layer->width=layer->movie->decoder.width();layer->height=layer->movie->decoder.height();
    }
    result = state_->own(std::move(layer));
  });
  return result;
}

ShowLayer *ShowHost::freeze(ShowLayer *source,double seconds) {
  ShowLayer *result=nullptr;
  state_->invoke([&] {
    auto *image=source->image.get();
    if (!image) throw std::runtime_error("freeze requires an ImageLayer");
    // Layer wrappers live until show teardown. Bound cumulative snapshot storage.
    constexpr std::size_t limit=64*1024*1024;
    const auto bytes=std::size_t(image->w)*image->h*4;
    if (bytes>limit-state_->frozen_bytes) throw std::runtime_error("frozen images exceed 64 MiB");
    auto layer=std::make_unique<ShowLayer>();
    layer->image.reset(SDL_CreateSurface(image->w,image->h,freej_mixer::pixel_format()));
    check(bool(layer->image),"allocate frozen image");
    const auto frame=source->filters.process({image->pixels,image->w,image->h,image->pitch},seconds);
    // Filter output is borrowed until the next sample. Copy straight BGRA,
    // including transparent pixels, without applying placement or opacity.
    for (int y=0;y<frame.height;++y)
      std::memcpy(static_cast<Uint8*>(layer->image->pixels)+std::size_t(y)*layer->image->pitch,
                  static_cast<const Uint8*>(frame.pixels)+std::size_t(y)*frame.pitch,frame.width*4);
    layer->width=image->w;
    layer->height=image->h;
    layer->operation=freej_mixer::Operation::source_alpha;
    result=state_->own(std::move(layer));
    state_->frozen_bytes+=bytes;
  });
  return result;
}

freej_image::Image ShowHost::snapshot(ShowLayer *layer) {
  freej_image::Image image{};
  state_->invoke([&] { image = freej_image::snapshot(layer->image.get()); });
  return image;
}

ShowLayer *ShowHost::create(Artwork kind, int width, int height, const std::string &registration) {
  if (width < 1 || height < 1 || width > 4096 || height > 4096)
    throw std::runtime_error("layer dimensions must be in [1, 4096]");
  ShowLayer *result = nullptr;
  state_->invoke([&] {
    auto layer = std::make_unique<ShowLayer>();
    layer->width = width;
    layer->height = height;
    layer->operation = freej_mixer::Operation::source_alpha;
    layer->natural_size = kind == Artwork::text;
    if (kind == Artwork::generator) {
      auto source = state_->registry.create_generator(registration);
      if (!source->prepare_frame(width, height))
        throw std::runtime_error("cannot initialize frei0r source (dimensions must be multiples of 8 in [8, 2048])");
      layer->generator = std::move(source);
#ifdef WITH_LUNASVG
    } else if (kind == Artwork::svg) {
      layer->svg = std::make_unique<SvgArtwork>(width, height);
#endif
    } else {
      layer->drawing = std::make_unique<Drawing>(width, height);
      if (kind == Artwork::geometry)
        freej_engine::observation::apply_vector_command(layer->drawing->paint(),
                                                       {VectorOp::color, {double(0xffffffffu)}, 1});
    }
    result = state_->own(std::move(layer));
  });
  return result;
}

// JS can edit its artwork between run() calls. The event thread only reads the
// artwork during run(), when the JS worker is waiting for its native request.
Drawing &ShowHost::drawing(ShowLayer *layer) {
  if (!layer->drawing) throw std::runtime_error("expected a drawing layer");
  return *layer->drawing;
}
#ifdef WITH_LUNASVG
SvgArtwork &ShowHost::svg(ShowLayer *layer) { return *layer->svg; }
#endif
std::shared_ptr<FilterInstance> ShowHost::generator(ShowLayer *layer) {
  if (!layer->generator) throw std::runtime_error("expected a GeneratorLayer");
  return layer->generator;
}
void ShowHost::set_fps(double fps) {
  state_->invoke([&] { state_->fps = fps; });
  if (!state_->output) state_->pacing.rate(fps, pacing_now());
}
void ShowHost::set_clear(bool clear) {
  state_->invoke([&] { state_->clear = clear; });
}
void ShowHost::attach(ShowLayer *layer) {
  bool clock_changed = false;
  state_->invoke([&] {
    if (layer->attached) throw std::runtime_error("layer is already attached");
    if (!state_->output && !state_->primary && layer->movie) {
      state_->primary=layer;
      state_->capture=std::make_unique<Capture>(layer->movie->decoder);
      state_->audio=std::make_unique<Audio>(layer->movie->decoder,*state_->capture);
      clock_changed = true;
    }
    layer->attached=true;state_->stack.push_back(layer);
  });
  if (clock_changed) state_->pacing.enter(pacing_now());
}
void ShowHost::start(ShowLayer *layer,bool active) {
  state_->invoke([&] { if (!layer->started && active) layer->start_time=state_->clock;layer->started=active; });
}
int ShowHost::dimension(ShowLayer *layer,bool height) {
  if (layer->drawing)
    return height ? cairo_image_surface_get_height(layer->drawing->surface()) :
                    cairo_image_surface_get_width(layer->drawing->surface());
  return height ? layer->height : layer->width;
}
int ShowHost::canvas_dimension(bool height) {
  int value = 0;
  state_->invoke([&] { value = height ? state_->canvas->h : state_->canvas->w; });
  return value;
}
void ShowHost::move(ShowLayer *layer, int x, int y) {
  state_->invoke([&] {
    layer->natural_size = true;
    layer->x = x;
    layer->y = y;
    layer->placement.box.reset();
  });
}
void ShowHost::place(ShowLayer *layer,const freej_show::Placement &placement) {
  state_->invoke([&] { if(!layer->attached) throw std::runtime_error("attach the layer before placing it");layer->placement=placement; });
}
void ShowHost::blit(ShowLayer *layer,const std::string &operation) {
  state_->invoke([&] {
    if (operation=="SDL" || operation=="RGB") layer->operation=freej_mixer::Operation::sdl;
    else if(operation=="SRCALPHA") layer->operation=freej_mixer::Operation::source_alpha;
    else if(operation=="NEG") layer->operation=freej_mixer::Operation::negative;
    else throw std::runtime_error("unsupported Windows blit: "+operation);
  });
}
void ShowHost::add_filter(ShowLayer *layer,const std::shared_ptr<FilterInstance> &filter) {
  state_->invoke([&] {
    if (!state_->attached_filters.insert(filter.get()).second) throw std::runtime_error("Filter is already attached to a layer");
    try { layer->filters.add(filter); }
    catch (...) { state_->attached_filters.erase(filter.get()); throw; }
  });
}
std::shared_ptr<FilterInstance> ShowHost::filter(const std::string &id) {
  std::shared_ptr<FilterInstance> result;
  state_->invoke([&] {
    using freej_engine::LiveEffect;
    const auto split=id.find(':');
    const auto name=split==std::string::npos ? id : id.substr(split+1);
    const bool gpu=id.starts_with("gpu:");
    const bool cpu=id.starts_with("native:");
    if (gpu || cpu || split==std::string::npos) {
      LiveEffect effect;
      if (name=="sobel") effect.operation=freej_ops::Operation::sobel;
      else if (name=="glow") effect.operation=freej_ops::Operation::glow;
      else if (gpu || cpu) throw std::runtime_error("unknown filter registration: "+id);
      if (effect) {
        bool available=false;
#if defined(FREEJ_GPU_SHOW) && FREEJ_NATIVE_GPU_EFFECTS
        available=bool(state_->gpu_show);
#endif
        if (gpu && !available)
          throw std::runtime_error(id+" requires live Vulkan playback with GPU effects enabled");
        if (gpu) effect.route=LiveEffect::Route::gpu;
        else if (cpu || !available) effect.route=LiveEffect::Route::cpu;
        result=std::make_shared<freej_engine::NativeFilter>(effect);
        return;
      }
    }
    if (id.starts_with("frei0r:")) {
      if (name.empty() || name.find(':')!=std::string::npos)
        throw std::runtime_error("invalid frei0r filter name");
      result=state_->registry.create_filter(name);
    } else result=state_->registry.create_filter(id);
  });
  return result;
}
void ShowHost::run(double seconds) {
#ifdef FREEJ_PLAYBACK_TESTING
  std::optional<PacingProbe::Call> probe_call;
  if (auto &probe = pacing_probe(); probe.enabled) probe_call.emplace(probe, state_->output != nullptr, seconds);
#endif
  const auto work = [&] { state_->invoke([&] {
    if (seconds<0) throw std::runtime_error("Windows run duration must be nonnegative");
    if (state_->output) {
      const auto &output = *state_->output;
      const auto remaining = output.frames - state_->exported;
      const auto count = seconds == 0 ? std::min<std::int64_t>(1, remaining) :
        static_cast<int>(std::min<double>(remaining, std::ceil(seconds * output.fps_num / output.fps_den)));
      for (int i = 0; i < count && !state_->stopped; ++i) {
        freej_engine::advance_show_tick(state_->exported, output.frames, [&](auto index) {
          state_->clock = av_rescale_rnd(index, million * output.fps_den, output.fps_num, AV_ROUND_DOWN);
          state_->render();
          return true;
        });
      }
      state_->clock = av_rescale_rnd(state_->exported, million * output.fps_den, output.fps_num, AV_ROUND_DOWN);
      if (!freej_engine::show_tick_pending(state_->exported, output.frames)) state_->stop();
      return;
    }
    const auto begin=state_->clock;
    const auto origin=Clock::now();
    auto progress=origin;
    auto previous=state_->clock;
    if (!state_->playback_origin) state_->playback_origin=origin;
    while (!state_->stopped) {
      state_->events();
      if (state_->stopped) break;
      // The existing BASE queue remains master, including its early-drain
      // monotonic continuation. Silent sources share the playback origin.
      state_->clock=state_->audio && state_->audio->stream ? state_->audio->played() : elapsed(*state_->playback_origin);
      if (state_->clock>previous) progress=Clock::now();
      if (elapsed(progress)>5000000) throw std::runtime_error("primary show clock stalled for five seconds");
      previous=state_->clock;
      state_->render();
      ++state_->live_frame;
      if (seconds==0 || double(state_->clock-begin)/million>=seconds) break;
      {
        freej_engine::observation::Phase waiting(freej_engine::observation::Stage::intentional_wait);
        SDL_Delay(1);
      }
    }
    if (!state_->stopped) state_->snapshot();
  }); };
  if (state_->output || seconds != 0) {
    state_->pacing.reset();
    work();
  } else {
    std::optional<freej_engine::observation::Phase> waiting;
#ifdef FREEJ_PLAYBACK_TESTING
    if (auto &probe = pacing_probe(); probe.enabled) probe.now += probe.work;
#endif
    const bool complete = state_->pacing.step(work, pacing_now, [&] { return state_->stopped.load(); },
      [&](LiveStep::Tick wait) {
        // Keep one bounded diagnostic span for the contiguous wait, rather
        // than consuming a ledger slot for every cancellation poll.
        if (!waiting) waiting.emplace(freej_engine::observation::Stage::intentional_wait);
        pacing_sleep(wait);
      });
    waiting.reset();
    if (!complete) throw ShowCancelled();
  }
}
freej_show::Clock ShowHost::clock() const {
  if (const auto *out = state_->output)
    return {state_->exported, out->fps_num, out->fps_den, out->frames};
  const auto fps = std::llround(state_->fps * 1000000);
  const auto divisor = std::gcd(fps, 1000000LL);
  return {state_->live_frame, fps / divisor, 1000000 / divisor, -1};
}

void ShowHost::timeline(const std::string &file, const ShowExport &output, TimelineSink sink) {
  state_->output = &output;
  state_->size(output.width, output.height);
  state_->sized = true;
  state_->timeline_sink = std::move(sink);
  evaluate_show(*this, file, true);
}

void ShowHost::execute(const std::string &file, const ShowExport *output, const std::filesystem::path &record,
                       FrameSink sink) {
  if (!freej_show::local_script(std::filesystem::u8path(file)))
    throw std::runtime_error("cannot open script: " + file);
  state_->output = output;
  if (output) {
    state_->size(output->width, output->height);
    state_->sized = true;
    if (sink) state_->sink = std::move(sink);
    else {
      state_->monitor = std::make_unique<freej_show::Monitor>(output->monitor, output->width, output->height,
                                                             double(output->fps_num) / output->fps_den);
      state_->writer = std::make_unique<ShowWriter>(*output);
    }
  } else {
    state_->video.start(SDL_INIT_VIDEO, "initialize show");
    if (!record.empty()) state_->recording = std::make_unique<freej_show::LiveRecording>(record);
    state_->window.reset(SDL_CreateWindow("FreeJ",640,360,SDL_WINDOW_RESIZABLE|SDL_WINDOW_HIGH_PIXEL_DENSITY));
    check(bool(state_->window), "create show window");
#ifdef FREEJ_GPU_SHOW
    if(!state_->recording && selected_display()=="vulkan" && allows_software_framebuffer() &&
        freej_gpu::DeviceOwner::is_native_thread()) {
        state_->gpu_show=std::make_unique<freej_gpu::LiveShow>(*state_->window,0,state_->pacing.uses_deadlines());
        if(!display_driver.empty())std::cerr << "FreeJ display=vulkan\n";
      } else
#endif
    state_->presenter.open(state_->window.get());
    state_->size(640, 360);
  }
  auto worker=std::async(std::launch::async,[&] { return evaluate_show(*this,file); });
  try {
    while(worker.wait_for(std::chrono::milliseconds(0))!=std::future_status::ready) {
      if (!output) state_->events();
      std::function<void()> task;
      { std::unique_lock lock(state_->queue_mutex);
        // Wake immediately for JS work, but keep polling SDL events while idle.
        state_->queue_ready.wait_for(lock,std::chrono::milliseconds(1),
                                     [&] { return !state_->tasks.empty(); });
        if (!state_->tasks.empty()) { task=std::move(state_->tasks.front());state_->tasks.pop_front(); } }
      if(task) task();
    }
  } catch (...) {
    auto failure=std::current_exception();
    state_->stop();
    // Complete any native request so the interrupted worker can unwind.
    while(worker.wait_for(std::chrono::milliseconds(1))!=std::future_status::ready) {
      std::function<void()> task;
      { std::lock_guard lock(state_->queue_mutex);
        if(!state_->tasks.empty()) {task=std::move(state_->tasks.front());state_->tasks.pop_front();} }
      if(task) task();
    }
    try { worker.get(); } catch (...) {}
    std::rethrow_exception(failure);
  }
  worker.get();
  if (state_->recording) state_->recording->finish();
  if (output && !state_->cancelled) {
    if (state_->exported != output->frames)
      throw std::runtime_error("show ended before the requested frame count (wrote " +
                               std::to_string(state_->exported) + " frames)");
    if (state_->writer) state_->writer->finish();
  }
}
int show(const std::string &file, const ShowExport *output, LivePacing pacing, const std::filesystem::path &record) {
  int result;
  try {
    if (!JS_Init()) throw std::runtime_error("cannot initialize pinned SpiderMonkey");
    struct Shutdown { ~Shutdown() { JS_ShutDown(); } } shutdown;
    ShowHost host(pacing);
    host.execute(file, output, record);
    result = 0;
  }
  catch(const std::exception &failure) {std::cerr<<"freej: "<<failure.what()<<'\n';result=1;}
  SDL_Quit();return result;
}
}
