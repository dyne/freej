#include "record_cli.h"
#include "record_live.h"
#include "live.h"
#include "../engine/interrupt_signal.h"
#include "../editor/show.h"
#include <context.h>
#include <screen.h>
#include <layer.h>
#include <jsparser.h>
#include <map>
#include <cstdio>
namespace freej_gpu {
void record_show_setup(Context &context,RecordingFileOptions options,std::int64_t frames,int fps,
                       const std::string &script,const std::vector<std::string> &inputs) {
  if(fps<=0 || fps>1000)throw std::runtime_error("recording cadence must be 1..1000");
  if(!script.empty())options.inputs.emplace_back(script);
  for(const auto &input:inputs)options.inputs.emplace_back(input);
  std::map<std::filesystem::path,std::string> original_inputs;
  for(const auto &input:options.inputs) {
    if(!std::filesystem::is_regular_file(input))throw std::runtime_error("recording input must be an existing local file");
    original_inputs.emplace(std::filesystem::canonical(input),freej_edit::digest_file(input));
  }
  auto validate_inputs=[&] {
    for(const auto &[path,digest]:original_inputs)if(freej_edit::digest_file(path)!=digest)
      throw std::runtime_error("recording input changed; previous destination preserved");
  };
  RecordingConfig probe;probe.width=context.screen->geo.w;probe.height=context.screen->geo.h;
  probe.format=freej_engine::FrameFormat::bgra32;probe.time_base_num=1;probe.time_base_den=fps;probe.byte_limit=32*1024*1024;
  // Qualification without opening output precedes all JavaScript/live work.
  {RecordingFile qualification(options);if(!qualification.preflight(probe))throw std::runtime_error("VA-API recording preflight: "+qualification.error());}
  context.show_callback_only=true;context.show_end_frame=frames;context.show_fps_num=fps;context.show_fps_den=1;
  context.show_frame_output=[](ViewPort&){throw std::runtime_error("recording setup cannot evaluate live frames");};
  struct Restore {Context &context;~Restore(){context.show_frame_output={};context.show_callback_only=false;}} restore{context};
  if(!script.empty() && (!context.js->open(script.c_str()) || !context.js->has_show_callback()))
    throw std::runtime_error("recording requires a readable show with an on_show_frame callback");
  if(context.show_failure)std::rethrow_exception(context.show_failure);
  std::vector<std::unique_ptr<Layer>> layers;
  struct Detach {ViewPort *view;std::vector<std::unique_ptr<Layer>> &layers;
    ~Detach(){for(auto &layer:layers)view->rem_layer(layer.get());}} detach{context.screen,layers};
  for(const auto &path:inputs) {
    if(!std::filesystem::is_regular_file(path))throw std::runtime_error("recording input must be an existing local file");
    std::unique_ptr<Layer> layer(context.open(const_cast<char*>(path.c_str())));
    if(!layer || !layer->samples_on_show_clock() || !context.screen->add_layer(layer.get()))
      throw std::runtime_error("recording input could not be opened on the show clock; use a supported show source");
    layers.push_back(std::move(layer));
  }
  context.show_frame_output={};validate_inputs();record_show(context,std::move(options),frames,validate_inputs);
}
void record_show(Context &context,RecordingFileOptions options,std::int64_t count,const std::function<void()> &validate_inputs) {
  if(count<=0 || count>1000000 || context.show_frame || context.screens.len()!=1 || context.show_frame_output ||
     context.show_fps_num<=0 || context.show_fps_num>1000 || context.show_fps_den!=1)
    throw std::runtime_error("recording requires one viewport, a new show, 1..1000000 frames, and an integer cadence 1..1000");
  auto *screen=context.screens.selected();if(!screen)throw std::runtime_error("recording viewport unavailable");
  auto *sound=context.show_soundtrack.get();
  RecordingConfig config;config.width=screen->geo.w;config.height=screen->geo.h;
  config.format=freej_engine::FrameFormat::bgra32;config.time_base_num=1;config.time_base_den=context.show_fps_num;
  config.byte_limit=32*1024*1024;
  if(sound) {config.channels=sound->channels();config.sample_rate=sound->rate();options.inputs.push_back(sound->media().path);}
  std::map<std::filesystem::path,std::string> identities;
  auto track=[&](const std::filesystem::path &path) {
    std::error_code ec;if(path.empty() || !std::filesystem::is_regular_file(path,ec))return;
    auto key=std::filesystem::canonical(path);
    auto destination=std::filesystem::weakly_canonical(options.destination);
    if(key==destination || std::filesystem::equivalent(key,destination,ec))throw std::runtime_error("recording must not replace a show input");
    if(!identities.contains(key))identities.emplace(key,freej_edit::digest_file(key));
  };
  auto track_layers=[&] {
    std::vector<std::string> paths;
    {std::lock_guard<Linklist<Layer>> lock(screen->layers);
      for(auto *layer=screen->layers.begin();layer;layer=static_cast<Layer*>(layer->next))paths.emplace_back(layer->get_filename());}
    for(const auto &path:paths)track(path);
  };
  for(const auto &path:options.inputs)track(path);track_layers();
  auto backend=std::make_shared<RecordingFile>(options);RecordingSink sink;
  if(!sink.start(config,backend))throw std::runtime_error("VA-API recording preflight: "+backend->error());
  auto check=[&] {
    if(freej_engine::InterruptSignal::requested() || context.quit)throw std::runtime_error("recording cancelled; previous destination preserved");
  };
  auto input=[&] {
    SDL_PumpEvents();SDL_Event event;
    for(unsigned n=0;n<64 && SDL_PollEvent(&event);++n) {
      if(event.type==SDL_EVENT_QUIT || (event.type==SDL_EVENT_KEY_DOWN && event.key.key==SDLK_ESCAPE))context.quit=true;
      if(event.type==SDL_EVENT_KEY_DOWN && !event.key.repeat && (event.key.mod&SDL_KMOD_CTRL) && event.key.key==SDLK_F)screen->fullscreen();
    }
    check();
  };
  auto settle=[&] {
    auto progress=sink.poll();if(progress==RecordingProgress::failed)throw std::runtime_error(backend->error());
    if(sink.size()) {input();backend->wait_for_progress(std::chrono::milliseconds(10));}
  };
  struct Restore {Context &context;~Restore(){context.show_frame_output={};}} restore{context};
  std::uint64_t downloads=0,snapshot_ns=0;
  context.show_frame_output=[&](ViewPort &view) {
    check();if(&view!=screen || context.screens.len()!=1 || context.show_soundtrack.get()!=sound)
      throw std::runtime_error("recording viewport or soundtrack changed");
    track_layers();view.show();
    if(live_failed() || !live_stats(view).fatal.empty())throw std::runtime_error("recording viewport failed");
    const auto n=context.show_frame;RecordingStamp stamp;
    stamp.frame=n;stamp.pts=n;stamp.duration=1;
    std::vector<float> audio;
    if(sound) {
      const auto rate=std::int64_t(config.sample_rate),fps=context.show_fps_num;
      stamp.first_sample=(n*rate+fps-1)/fps;stamp.end_sample=((n+1)*rate+fps-1)/fps;
      audio=sound->read(stamp.first_sample,stamp.end_sample,check).samples;
    }
    auto before=live_stats(view).costs.download_bytes;auto start=std::chrono::steady_clock::now();
    auto submitted=record_live(view,sink,stamp,audio);
    downloads+=live_stats(view).costs.download_bytes-before;
    snapshot_ns+=std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-start).count();
    if(submitted!=RecordingSubmit::queued)
      throw std::runtime_error("recording frame rejected: "+backend->error());
  };
  for(std::int64_t n=0;n<count;++n) {
    // Reserve room before evaluating the next stateful source. Input stays
    // serviceable during pressure; no completed tick is replayed or lost.
    while(sink.size())settle();input();context.cafudda(0.0);
  }
  for(;;) {
    auto progress=sink.finish();
    if(progress==RecordingProgress::failed)throw std::runtime_error("recording failed: "+backend->error());
    if(progress==RecordingProgress::complete)break;
    input();backend->wait_for_progress(std::chrono::milliseconds(10));
  }
  if(context.show_frame!=count || backend->stats().frames!=std::uint64_t(count))throw std::runtime_error("recording did not complete the requested frame count");
  track_layers();
  for(const auto &[path,digest]:identities)if(freej_edit::digest_file(path)!=digest)
    throw std::runtime_error("recording input changed; previous destination preserved");
  if(validate_inputs)validate_inputs();
  if(!backend->publish([&]{return freej_engine::InterruptSignal::requested() || context.quit;}))
    throw std::runtime_error(backend->error());
  const auto stats=backend->stats();
  const char *encoder="h264_vaapi",*transfer="fenced-staging";
#ifdef FREEJ_GPU_TESTING
  if(!options.test_encoder.empty()) {encoder=options.test_encoder.c_str();transfer="software-test";}
#endif
  std::fprintf(stderr,"Recording committed: frames=%llu audio_samples=%llu RGB_staged_bytes=%llu NV12_upload_bytes=%llu conversion_ns=%llu upload_ns=%llu download_bytes=%llu snapshot_ns=%llu presents=%llu encoder=%s transfer=%s\n",
    (unsigned long long)stats.frames,(unsigned long long)stats.audio_samples,(unsigned long long)stats.staged_bytes,
    (unsigned long long)stats.upload_bytes,(unsigned long long)stats.conversion_ns,(unsigned long long)stats.upload_ns,
    (unsigned long long)downloads,(unsigned long long)snapshot_ns,(unsigned long long)live_stats(*screen).presents,encoder,transfer);
}
}
