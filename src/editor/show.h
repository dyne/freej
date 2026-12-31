#ifndef FREEJ_EDITOR_SHOW_H
#define FREEJ_EDITOR_SHOW_H

#include "media.h"
#include "../engine/composition_tick.h"
#include "../engine/show_tick.h"
#include "../show_request.h"

struct SDL_AudioStream;

namespace freej_edit {

class ShowSoundtrack {
public:
  ShowSoundtrack(const std::filesystem::path &path,int stream,Rational fade_start,Rational fade_end);
  ~ShowSoundtrack();
  int channels() const { return channels_; }
  int rate() const { return rate_; }
  const MediaInfo &media() const { return media_; }
  freej_engine::PreparedAudio read(std::int64_t first,std::int64_t end,const std::function<void()> &checkpoint={});
  void play_frame(std::int64_t frame,std::int64_t fps_num,std::int64_t fps_den);
private:
  MediaInfo media_;
  AudioStreamReader reader_;
  AudioBlock block_;
  Rational origin_;
  int channels_,rate_;
  Rational fade_start_,fade_end_;
  bool eof_=false;
  SDL_AudioStream *device_=nullptr;
};

// A saved edit evaluates each show on the sequence cadence. Stateful shows
// replay from frame zero when a seek moves before their current position.
class TimelineShow {
public:
  TimelineShow(const std::filesystem::path &path,int width,int height,freej_show::Ratio cadence,freej_show::Ratio end);
  ~TimelineShow();
  freej_engine::FrameLease frame(std::int64_t index,const std::function<void()> &checkpoint,
      std::stop_token stop={});
private:
  class Host {
  public:
    virtual ~Host() = default;
    virtual freej_engine::FrameLease advance(std::int64_t index,const std::function<void()> &checkpoint,
        std::stop_token stop) = 0;
  };
  struct State;
  std::unique_ptr<Host> open(std::stop_token stop);
  const std::filesystem::path path_;
  const int width_,height_;
  const freej_show::Ratio cadence_;
  const std::int64_t count_;
  freej_engine::ShowFrameSlot frames_;
  std::unique_ptr<Host> host_;
};

Rational show_time_argument(const std::string &text,const char *field);
enum class GpuMode;
Json show_command(int argc,char **argv,GpuMode gpu_mode);

}
#endif
