#include "show.h"
#include "../show_export.h"
#include "../show_request.h"
#include "sheet.h"
#include "layout.h"
#include "local_write.h"
#include "render.h"
#include "../engine/interrupt_signal.h"
#include "../engine/frame_diagnostics.h"
#include "../rgba_pixels.h"

#include <context.h>
#include <jsparser.h>
#include <sdl_screen.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <exception>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>

namespace freej_edit {
namespace {

[[noreturn]] void invalid(const char *field,const char *message) {
  throw Error("invalid_request",field,message);
}

std::int64_t unsigned_argument(std::string_view text,const char *field) {
  try { return freej_show::nonnegative_integer(text); }
  catch (const std::invalid_argument &error) { invalid(field,error.what()); }
}

MediaInfo soundtrack_media(const std::filesystem::path &path,int stream) {
  if (!std::filesystem::is_regular_file(path)) invalid("/soundtrack","expected a local audio file");
  auto media=inspect(path);
  if (stream<0 || std::size_t(stream)>=media.streams.size() ||
      std::get<std::string>(media.streams[stream].at("type").value)!="audio")
    invalid("/soundtrack/stream","expected an audio stream index");
  return media;
}

int audio_value(const MediaInfo &media,int stream,const char *key) {
  return int(std::get<std::int64_t>(media.streams[stream].at(key).value));
}

struct ShowOptions {
  std::filesystem::path script,output;
  Rational cadence,duration;
  int width=0,height=0;
  std::optional<std::int64_t> frame;
  freej_preview::Frames frames;
  DeliveryPreset preset=default_show_delivery();
  bool list_presets=false;
  freej_show::MonitorMode monitor=freej_show::MonitorMode::off;
};

ShowOptions show_options(int argc,char **argv) {
  if (argc<4 || std::string_view(argv[3]).starts_with("-"))
    invalid("/show","expected a trusted local JavaScript file");
  ShowOptions options;
  options.script=argv[3];
  const bool still=std::string_view(argv[1])=="frame";
  const bool preview=std::string_view(argv[1])=="preview";
  std::set<std::string_view> seen;
  for (int i=4;i<argc;++i) {
    std::string_view option=argv[i];
    if (!seen.insert(option).second) invalid("/arguments","repeated show option");
    if (option=="--json") continue;
    if (i+1>=argc) invalid("/arguments","missing show option value");
    const std::string value=argv[++i];
    if (option=="-o") options.output=value;
    else if (option=="--size" && i+1<argc) {
      auto width=unsigned_argument(value,"/size"),height=unsigned_argument(argv[++i],"/size");
      if (!freej_show::valid_canvas(width,height,8192))
        invalid("/size","expected positive dimensions up to 8192 and at most 16777216 pixels");
      options.width=int(width); options.height=int(height);
    } else if (option=="--fps") options.cadence=show_time_argument(value,"/fps");
    else if (option=="--duration" && !still && !preview) options.duration=show_time_argument(value,"/duration");
    else if (option=="--monitor" && !still && !preview) {
      try { options.monitor=freej_show::monitor_mode(value); }
      catch (const std::invalid_argument &e) { invalid("/monitor",e.what()); }
    }
    else if (option=="--frames" && preview) options.frames=preview_frames(value);
    else if (option=="--frame" && still) options.frame=unsigned_argument(value,"/frame");
    else if (option=="--preset" && !still && !preview && !value.empty()) {
      if (value=="list") options.list_presets=true;
      else options.preset=delivery_preset(value);
    }
    else invalid("/arguments","unsupported show option or preset");
  }
  if (options.list_presets) return options;
  if (!freej_show::local_script(options.script))
    invalid("/show","expected a trusted local JavaScript file");
  options.script=std::filesystem::canonical(options.script);
  if (!options.width || options.output.empty() ||
      !freej_show::valid_cadence({options.cadence.num,options.cadence.den}))
    invalid("/arguments","show output requires --size W H, --fps (1..240) and -o FILE");
  if (preview) {
    if (options.frames.empty()) invalid("/frames","show preview requires --frames N,N,... or --screen");
    check_sheet_path(options.output);
    options.duration=Rational(options.frames.back()+1)*Rational(options.cadence.den,options.cadence.num);
  } else if (still) {
    if (!options.frame || *options.frame>=10000000) invalid("/frame","expected --frame N below 10000000");
    options.duration=Rational(*options.frame+1)*Rational(options.cadence.den,options.cadence.num);
  } else if (!(Rational()<options.duration)) invalid("/duration","expected a positive --duration");
  return options;
}

SdlScreen *add_offscreen_viewport(Context &context,int width,int height) {
  auto viewport=std::make_unique<SdlScreen>(true);
  if (!viewport->init(width,height,32) || !context.add_screen(viewport.get()))
    throw Error("unavailable_capability","/canvas","could not initialize the offscreen viewport");
  return viewport.release();
}

freej_engine::FrameLease capture_show_viewport(ViewPort &view) {
  auto previous=freej_engine::FrameAccess::viewport(view);
  freej_engine::FrameAccess::capture(view,true);
  auto next=freej_engine::FrameAccess::viewport(view);
  if (!next || next==previous)
    throw Error("output_error","/show","viewport did not publish a new picture");
  return next;
}

bool interrupted() { return freej_engine::InterruptSignal::requested(); }

void check_interrupt() {
  if (interrupted()) throw Error("interrupted","/show","show evaluation interrupted");
}

// One queued viewport generation supplies backpressure to the script. The
// encoder cannot publish until the script has finished successfully.
class ShowDelivery {
public:
  ShowDelivery(const ShowOptions &options,const Project &project,ShowSoundtrack *soundtrack,
               const std::function<void()> &check_inputs,GpuMode gpu_mode)
    : worker_([this,&options,&project,soundtrack,check_inputs,gpu_mode] {
      try {
        result_=render_show_delivery(project,options.output,options.preset,
            [&](const auto &request) {
              freej_engine::CompletedComposition completed;
              completed.request=request;
              {
                std::unique_lock lock(mutex_);
                changed_.wait(lock,[&] { return picture_ || cancelled_; });
                if (cancelled_) throw Error("interrupted","/show","show evaluation interrupted");
                completed.views.push_back(std::move(picture_));
                changed_.notify_all();
              }
              if (soundtrack)
                completed.audio=soundtrack->read(request.first_sample,request.end_sample,check_interrupt);
              return completed;
            },[&] {
              std::unique_lock lock(mutex_);
              changed_.wait(lock,[&] { return finished_ || cancelled_; });
              if (cancelled_) throw Error("interrupted","/show","show evaluation interrupted");
              lock.unlock();
              check_inputs();
            },interrupted,gpu_mode);
      } catch (...) {
        std::lock_guard lock(mutex_);
        failure_=std::current_exception();
        changed_.notify_all();
      }
    }) {}
  ~ShowDelivery() {
    {
      std::lock_guard lock(mutex_);
      cancelled_=true;
      changed_.notify_all();
    }
    if (worker_.joinable()) worker_.join();
  }
  void put(freej_engine::FrameLease frame) {
    std::unique_lock lock(mutex_);
    changed_.wait(lock,[&] { return !picture_ || failure_; });
    if (failure_) std::rethrow_exception(failure_);
    picture_=std::move(frame);
    changed_.notify_all();
  }
  Json finish() {
    {
      std::lock_guard lock(mutex_);
      finished_=true;
      changed_.notify_all();
    }
    worker_.join();
    if (failure_) std::rethrow_exception(failure_);
    return std::move(result_);
  }
private:
  std::mutex mutex_;
  std::condition_variable changed_;
  freej_engine::FrameLease picture_;
  bool finished_=false,cancelled_=false;
  std::exception_ptr failure_;
  Json result_;
  std::thread worker_;
};

Json write_frame(const ShowOptions &options,const freej_engine::Frame &picture) {
  const auto output=std::filesystem::absolute(options.output);
  const auto extension=output.extension();
  if (extension!=".png" && extension!=".rgba") invalid("/output","expected a new .png or .rgba file");
  const auto stride=options.width*4;
  std::string bytes(std::size_t(stride)*options.height,'\0');
  auto *pixel=reinterpret_cast<std::uint8_t *>(bytes.data());
  for (auto native:picture.pixels) {
    freej_pixels::pack_rgba(pixel,native | 0xff000000u);
    pixel+=4;
  }
  if (extension==".png") {
    LayoutSurface surface(SDL_CreateSurfaceFrom(options.width,options.height,SDL_PIXELFORMAT_RGBA32,
        bytes.data(),stride),SDL_DestroySurface);
    if (!surface) throw Error("output_error","/output",SDL_GetError());
    save_layout({std::move(surface),{},{}},output.string());
  } else publish_local_file(output,bytes,"/output","RGBA frame",false);
  return Json::Object{{"ok",true},{"output",output.string()},{"frame",*options.frame},
      {"time",(Rational(*options.frame)*Rational(options.cadence.den,options.cadence.num)).json()},
      {"width",options.width},{"height",options.height},{"stride",stride}};
}

}

Rational show_time_argument(const std::string &text,const char *field) {
  try {
    const auto value=freej_show::parse_time(text);
    return Rational(value.num,value.den);
  } catch (const std::invalid_argument &error) { invalid(field,error.what()); }
}

ShowSoundtrack::ShowSoundtrack(const std::filesystem::path &path,int stream,Rational fade_start,Rational fade_end)
  : media_(soundtrack_media(path,stream)),reader_(media_.input_path(),stream),
    channels_(audio_value(media_,stream,"channels")),rate_(audio_value(media_,stream,"sample_rate")),
    fade_start_(fade_start),fade_end_(fade_end) {
  if (channels_<1 || channels_>8 || rate_<1) invalid("/soundtrack","unsupported soundtrack channel count or sample rate");
  if (!reader_.next(block_)) invalid("/soundtrack","the selected stream has no decoded samples");
  origin_=block_.begin;
}

ShowSoundtrack::~ShowSoundtrack() {
  if (device_) {
    SDL_DestroyAudioStream(device_);
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
  }
}

freej_engine::PreparedAudio ShowSoundtrack::read(std::int64_t first,std::int64_t end,const std::function<void()> &checkpoint) {
  freej_engine::PreparedAudio result;
  result.channels=channels_;
  result.samples.resize(std::size_t(end-first)*channels_);
  while (!eof_) {
    if (checkpoint) checkpoint();
    if (block_.samples.empty() && !reader_.next(block_,checkpoint)) {
      eof_=true;
      break;
    }
    if (block_.sample_rate!=rate_ || block_.channels!=channels_)
      throw Error("media_error","/soundtrack","decoded PCM format changed");
    const auto offset=ceiling((block_.begin-origin_)*Rational(rate_));
    const auto stop=offset+block_.count();
    const auto from=std::max(first,offset),until=std::min(end,stop);
    if (from<until)
      std::copy_n(block_.samples.data()+(from-offset)*channels_,std::size_t(until-from)*channels_,
          result.samples.data()+(from-first)*channels_);
    if (stop>end) break;
    block_={};
  }
  if (fade_start_<fade_end_) {
    const auto fade_start=fade_start_*Rational(rate_);
    const auto fade_end=fade_end_*Rational(rate_);
    const double begin=double(fade_start.num)/fade_start.den;
    const double finish=double(fade_end.num)/fade_end.den;
    for (auto sample=std::max(first,ceiling(fade_start));sample<end;++sample) {
      const auto gain=float(std::clamp((finish-sample)/(finish-begin),0.0,1.0));
      for (int channel=0;channel<channels_;++channel)
        result.samples[(sample-first)*channels_+channel]*=gain;
    }
  }
  return result;
}

void ShowSoundtrack::play_frame(std::int64_t frame,std::int64_t fps_num,std::int64_t fps_den) {
  if (!device_) {
    const SDL_AudioSpec format{SDL_AUDIO_F32,channels_,rate_};
    if (!SDL_InitSubSystem(SDL_INIT_AUDIO))
      throw Error("playback_error","/soundtrack",SDL_GetError());
    device_=SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK,&format,nullptr,nullptr);
    if (!device_) {
      SDL_QuitSubSystem(SDL_INIT_AUDIO);
      throw Error("playback_error","/soundtrack",SDL_GetError());
    }
    if (!SDL_ResumeAudioStreamDevice(device_))
      throw Error("playback_error","/soundtrack",SDL_GetError());
  }
  const auto grid=Rational(fps_den,fps_num)*Rational(rate_);
  auto pcm=read(ceiling(Rational(frame)*grid),ceiling(Rational(frame+1)*grid));
  if (!SDL_PutAudioStreamData(device_,pcm.samples.data(),int(pcm.samples.size()*sizeof(float))))
    throw Error("playback_error","/soundtrack",SDL_GetError());
}

struct TimelineShow::State final : Host {
  Context context;
  SdlScreen *viewport;
  State(const std::filesystem::path &path,int width,int height,freej_show::Ratio cadence,
        std::int64_t count,std::stop_token stop)
    : viewport(add_offscreen_viewport(context,width,height)) {
    context.poll_events=false;
    context.show_callback_only=true;
    context.show_fps_num=cadence.num;
    context.show_fps_den=cadence.den;
    context.show_end_frame=count;
    context.show_frame_output=[](ViewPort &){};
    std::stop_callback interrupt(stop,[&] { context.js->stop(); });
    const bool loaded=context.js->open(path.c_str());
    if (stop.stop_requested())
      throw freej_engine::CompositionFailure(freej_engine::CompositionError::cancelled,"composition cancelled");
    if (!loaded || !context.js->has_show_callback())
      throw Error("script_error","/show","timeline shows require an on_show_frame callback; "+path.string());
  }

  freej_engine::FrameLease advance(std::int64_t index,const std::function<void()> &checkpoint,
      std::stop_token stop) override {
    std::stop_callback interrupt(stop,[&] { context.js->stop(); });
    while (context.show_frame<=index) {
      if (checkpoint) checkpoint();
      if (context.quit) throw Error("script_error","/show","show ended before the requested frame");
      try {
        context.cafudda(0);
      } catch (...) {
        if (checkpoint) checkpoint();
        if (stop.stop_requested())
          throw freej_engine::CompositionFailure(freej_engine::CompositionError::cancelled,"composition cancelled");
        throw;
      }
      freej_engine::observation::returned();
    }
    return capture_show_viewport(*viewport);
  }
};

std::unique_ptr<TimelineShow::Host> TimelineShow::open(std::stop_token stop) {
  return std::make_unique<State>(path_,width_,height_,cadence_,count_,stop);
}

Json show_command(int argc,char **argv,GpuMode gpu_mode) {
  const auto options=show_options(argc,argv);
  if (options.list_presets) return delivery_preset_list();
  std::optional<freej_preview::Sheet> sheet;
  if (!options.frames.empty()) sheet.emplace(options.frames,options.width,options.height);
  else if (!options.frame) require_delivery(options.preset,false);
  else if (options.output.extension()!=".png" && options.output.extension()!=".rgba")
    invalid("/output","expected a new .png or .rgba file");
  if (options.frame && freej_show::check_output(std::filesystem::absolute(options.output),
      freej_show::OutputAccess::new_file).error!=freej_show::OutputError::none)
    invalid("/output","expected a new .png or .rgba file in an existing directory");
  const auto count=freej_show::frame_count({options.duration.num,options.duration.den},
      {options.cadence.num,options.cadence.den});
  if (!count) invalid("/duration","show exceeds the supported frame count");
  const auto script_digest=digest_file(options.script);
  freej_engine::InterruptSignal signals(true);
  Project project;
  project.project_path=options.script; // Also protects the input from replacement.
  project.document=Json::Object{{"revision",0}};
  project.width=options.width; project.height=options.height;
  project.cadence=options.cadence; project.finish=options.duration;
  if (!sheet && !options.frame) check_render_destination(project,options.output);
  Context context;
  auto *canvas=add_offscreen_viewport(context,options.width,options.height);
  freej_show::Monitor monitor(options.monitor,options.width,options.height,
                              double(options.cadence.num)/options.cadence.den);
  context.poll_events=false;
  context.show_fps_num=options.cadence.num;
  context.show_fps_den=options.cadence.den;
  context.show_end_frame=*count;
  freej_engine::FrameLease still;
  std::unique_ptr<ShowDelivery> delivery;

  auto check_inputs=[&] {
    if (digest_file(options.script)!=script_digest)
      throw Error("media_error","/show","script changed during evaluation");
    if (auto *soundtrack=context.show_soundtrack.get(); soundtrack &&
        digest_file(soundtrack->media().path)!=soundtrack->media().digest)
      throw Error("media_error","/soundtrack","soundtrack changed during evaluation");
  };
  context.show_frame_output=[&](ViewPort &view) {
    check_interrupt();
    if (options.monitor!=freej_show::MonitorMode::off)
      monitor.present(*canvas->sdl_screen,context.show_frame);
    if (sheet && !sheet->wants(context.show_frame)) return;
    if (options.frame && context.show_frame!=*options.frame) return;
    auto frame=capture_show_viewport(view);
    if (sheet) {
      sheet->capture(frame->pixels.data(),options.width*4);
      return;
    }
    if (options.frame) {
      still=std::move(frame);
      return;
    }
    if (!delivery) {
      auto *soundtrack=context.show_soundtrack.get();
      if (soundtrack) {
        project.sample_rate=soundtrack->rate();
        // Keep the soundtrack in the output collision checks without treating
        // it as a legacy picture source or decoding it a second time.
        project.source=soundtrack->media();
        project.audio_channels=soundtrack->channels();
      }
      delivery=std::make_unique<ShowDelivery>(options,project,soundtrack,check_inputs,gpu_mode);
    }
    delivery->put(std::move(frame));
  };

  auto watch=std::jthread([&](std::stop_token stop) {
    while (!stop.stop_requested() && !interrupted())
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    if (interrupted()) context.js->stop();
  });
  const bool loaded=context.js->open(options.script.c_str());
  check_interrupt();
  if (context.show_failure) std::rethrow_exception(context.show_failure);
  if (!loaded && !context.show_finished_run)
    throw Error("script_error","/show","show evaluation failed");
  while (freej_engine::show_tick_pending(context.show_frame,context.show_end_frame)) {
    context.cafudda(0); freej_engine::observation::returned();
  }
  if (sheet || options.frame) {
    check_inputs();
    if (sheet) return publish_sheet(*sheet,options.frames,options.output);
    return write_frame(options,*still);
  }
  return delivery->finish();
}
}
