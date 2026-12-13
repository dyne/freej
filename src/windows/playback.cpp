#include "playback.h"
#include "movie_decoder.h"
#include "mixer.h"
#include "mix.h"
#include <SDL3_image/SDL_image.h>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace freej_windows {
namespace {
using Decoder = freej_media::MovieDecoder;
using Clock = std::chrono::steady_clock;
constexpr std::int64_t million = 1000000;
void check(bool success, const char *what) {
  if (!success) throw std::runtime_error(std::string(what) + ": " + SDL_GetError());
}
template<class T, auto Destroy> using Handle = std::unique_ptr<T, decltype(Destroy)>;
std::int64_t elapsed(Clock::time_point from) {
  return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now()-from).count();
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

struct Audio {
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
    check(SDL_InitSubSystem(SDL_INIT_AUDIO), "initialize primary audio device");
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
    const auto sample_clock = (submitted-bytes/(channels*4LL))*million/rate;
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
  explicit Source(const std::string &path) : name(path) {
    if (!decoder.open(path.c_str())) throw std::runtime_error("open movie '"+path+"': "+decoder.last_error());
    if (decoder.width() <= 0 || decoder.height() <= 0) throw std::runtime_error("movie has no video: "+path);
    picture_limit = std::clamp<std::size_t>(64*1024*1024/
      (std::size_t(decoder.width())*decoder.height()*4), 2, 64);
  }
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
      switch (decoder.next(frame)) {
      case Decoder::Result::video:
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
  freej_mixer::Draw draw(int width, int height, Uint8 opacity) {
    return {{current.pixels.data(), decoder.width(), decoder.height(), decoder.width()*4},
            {0,0,width,height}, LayoutFit::contain, opacity};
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
    Source base(base_path);
    std::unique_ptr<Source> second;
    if (!second_path.empty()) second = std::make_unique<Source>(second_path);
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
    freej_mixer::Surface surface{SDL_CreateSurface(base.decoder.width(), base.decoder.height(),
        freej_mixer::pixel_format()), SDL_DestroySurface};
    check(bool(surface), "create composition surface");
    freej_mixer::Renderer mixer;
    MixControls controls;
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
      check(SDL_ClearSurface(surface.get(),0,0,0,1), "clear composition surface");
      std::vector<freej_mixer::Draw> draws;
      if (!base.current.pixels.empty()) draws.push_back(controls.draw(MixLayer::base, base.draw(surface->w,surface->h,255)));
      if (second && !second->current.pixels.empty()) {
        auto draw = second->draw(surface->w,surface->h,255);
#ifdef FREEJ_PLAYBACK_TESTING
        if (SDL_getenv("FREEJ_TEST_REFERENCE_PLACEMENT")) {
          draw.destination = {1,1,4,2}; draw.fit = LayoutFit::stretch;
        }
#endif
        draws.push_back(controls.draw(MixLayer::second,draw));
      }
      if (overlay) {
        freej_mixer::Draw draw{{overlay->pixels, overlay->w, overlay->h, overlay->pitch},
          {0,0,surface->w,surface->h}, LayoutFit::contain, 255, freej_mixer::Operation::source_alpha};
#ifdef FREEJ_PLAYBACK_TESTING
        if (SDL_getenv("FREEJ_TEST_REFERENCE_PLACEMENT")) {
          draw.destination = {1,1,3,2}; draw.fit = LayoutFit::stretch;
        }
#endif
        draws.push_back(controls.draw(MixLayer::overlay,draw));
      }
      if (const auto *error = mixer.render(surface.get(), draws)) throw std::runtime_error(error);
      auto *display = SDL_GetWindowSurface(window.get());
      check(display != nullptr, "get playback window surface");
      SDL_Rect destination{0,0,display->w,display->h};
      contain_layout_rect(destination,surface->w,surface->h);
      check(SDL_ClearSurface(display,0,0,0,1), "clear window letterbox");
      check(SDL_BlitSurfaceScaled(surface.get(), nullptr, display, &destination, SDL_SCALEMODE_NEAREST), "present composition");
      check(SDL_UpdateWindowSurface(window.get()), "update playback window");
      if (capture.trace && clock-last_capture >= 10000 && started) {
        capture.trace << clock << ',' << (base.current.pixels.empty() ? -1 : base.current.timestamp) << ','
          << (!second || second->current.pixels.empty() ? -1 : second->current.timestamp) << ','
          << audio.queued() << ',' << audio.submitted << ','
          << (base.current.pixels.empty() ? 0 : base.current.pixels[0]) << ','
          << (!second || second->current.pixels.empty() ? 0 : second->current.pixels[0]) << ','
          << display->w << ',' << display->h << ',' << destination.x << ',' << destination.y << ','
          << destination.w << ',' << destination.h << '\n';
        captured_pixels.resize(std::size_t(surface->w)*surface->h*4);
        check(SDL_ConvertPixels(surface->w, surface->h, surface->format, surface->pixels,
          surface->pitch, SDL_PIXELFORMAT_RGBA32, captured_pixels.data(), surface->w*4), "capture RGBA frame");
        capture.frames.write(reinterpret_cast<const char *>(captured_pixels.data()),captured_pixels.size());
        last_capture = clock;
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
