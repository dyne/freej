#pragma once
#include <video_layer.h>
#include <filter.h>
#include <filter_instance.h>
#include <tuple>
#include "engine/plane_access.h"

struct HeldMovieFilter : Filter {
  std::vector<double> times;
  std::vector<std::uint32_t> first_pixels;
  int type() override {return 0;}
  void init_parameters(Linklist<Parameter>&) override {}
  void update(FilterInstance*,double time,std::uint32_t *input,std::uint32_t *output) override {
    times.push_back(time);
    first_pixels.push_back(input[0]);
    for(unsigned n=0;n<34*22;++n)output[n]=input[n]^std::uint32_t(time*16);
  }
};

inline int held_movie_worker(SdlScreen &screen,VideoLayer &movie,const char *clip) {
  auto &worker=static_cast<JSyncThread&>(movie);
  const auto draw=[&](const char *name) {
    const auto before=live_stats(screen);
    screen.clear();screen.blit_layers();screen.show();
    const auto after=live_stats(screen);
    const auto bytes=after.costs.upload_bytes-before.costs.upload_bytes;
    const auto uploads=after.upload_calls-before.upload_calls;
    const auto hits=after.upload_cache_hits-before.upload_cache_hits;
    std::cout<<"NV12 residency "<<name<<" uploads="<<uploads<<" bytes="<<bytes<<" hits="<<hits<<std::endl;
    require(after.presents==before.presents+1 && after.costs.gpu_draws==before.costs.gpu_draws+1 &&
      after.costs.download_bytes==before.costs.download_bytes && after.cpu_composites==before.cpu_composites,
      "actual display-only movie draw");
    auto observed=capture_live(screen);
    require(observed && observed->pixels.size()==34*22,"observe committed movie");
    return std::tuple{bytes,uploads,hits,observed};
  };
  worker.thread_loop();
  auto initial=freej_engine::FrameAccess::raw_layer(movie);
  require(initial && initial->planes && !movie.buffer,"initial owned plane publication");
  auto [initial_bytes,initial_uploads,initial_hits,first_output]=draw("initial");
  auto first_pixels=initial->planes->rgb();
  require(initial_bytes==1122 && initial_uploads==1 && initial_hits==0 && first_output->pixels==first_pixels,
    "initial NV12 upload");
  movie.pause();
  for(unsigned n=0;n<2;++n) {
    worker.thread_loop();
    auto held=freej_engine::FrameAccess::raw_layer(movie);
    require(held && held->planes==initial->planes,"decoder did not hold the same owned planes");
    auto [bytes,uploads,hits,output]=draw("held");
    require(!bytes && !uploads && hits==1 && held==initial && output->pixels==first_pixels,
      "held movie repeated upload or publication");
  }
  {
    HeldMovieFilter filter;
    FilterInstance instance(&filter);
    require(instance.apply(&movie),"attach temporal movie filter");
    for(double time:{1.25,2.5}) {
      movie.fps.fps=time;
      worker.thread_loop();
      auto filtered=freej_engine::FrameAccess::raw_layer(movie);
      auto expected=first_pixels;
      for(auto &pixel:expected)pixel^=std::uint32_t(time*16);
      require(filtered && !filtered->planes && filtered->pixels==expected,"filter on paused movie input");
      auto [bytes,uploads,hits,output]=draw("filtered");
      require(bytes==34*22*4 && uploads==1 && !hits && output->pixels==expected,
        "time-varying filter output must upload separately");
    }
    require(filter.times==std::vector{1.25,2.5} && filter.first_pixels==std::vector(2,first_pixels[0]),
      "one filter invocation per tick on the same paused movie input");
  }

  movie.pause();
  movie.to_seek=237500;
  worker.thread_loop();
  auto sought=freej_engine::FrameAccess::raw_layer(movie);
  require(sought && sought->planes && sought->planes!=initial->planes && sought->generation!=initial->generation,
    "seek creates independent planes and generation");
  auto [seek_bytes,seek_uploads,seek_hits,seek_output]=draw("seek");
  require(seek_bytes==1122 && seek_uploads==1 && !seek_hits &&
    seek_output->pixels==sought->planes->rgb() && seek_output->pixels!=first_pixels,"seek reaches a different frame");

  require(movie.open(clip),"replace movie source");
  worker.thread_loop();
  auto replacement=freej_engine::FrameAccess::raw_layer(movie);
  require(replacement && replacement->planes && replacement->planes!=initial->planes &&
    replacement->generation!=initial->generation,"replacement creates independent planes");
  auto [new_bytes,new_uploads,new_hits,new_output]=draw("reopen");
  require(new_bytes==1122 && new_uploads==1 && !new_hits && new_output->pixels==first_pixels,"reopened source");
  require(first_output->pixels==first_pixels && initial->pixels.empty() && initial->planes->rgb()==first_pixels,
    "deferred source and observation survive seek and replacement");
  screen.rem_layer(&movie);
  movie.close();
  return 0;
}

inline int decode_worker(const char *destination,const char *clip,const std::string &mode) {
  if(mode=="decode-loss")enable_auto_live_for_test();
  else enable_live();
  SdlScreen screen;require(screen.init(34,22,32),"NV12 live screen");
  VideoLayer movie;require(movie.open(clip),"NV12 live input");
  require(screen.add_layer(&movie) && movie.set_blit("SDL"),"NV12 attach");
  if(mode=="decode-held")return held_movie_worker(screen,movie,clip);
  FilterInstance filter;
  const bool filtered=mode=="decode-filter";
  if(filtered)movie.filters.append(&filter); // Conservative CPU-only admission, even inactive.
  std::ofstream rgba(destination,std::ios::binary);
  const long seeks[]={-1,-1,237500,0,420001,750000,51000,300000,100000,700000,0,-1};
  unsigned tick=0;
  freej_engine::FrameLease retained;
  freej_engine::FrameLease before_loss;
  std::vector<std::uint32_t> before_loss_pixels;
  for(auto seek:seeks) {
    if(seek>=0)movie.to_seek=seek;
    static_cast<JSyncThread&>(movie).thread_loop();
    auto lease=freej_engine::FrameAccess::raw_layer(movie);
    retained=lease;
    require(bool(lease),"NV12 worker published frame");
    require(filtered ? !lease->planes && !lease->pixels.empty() : lease->planes && lease->pixels.empty(),
      "NV12 worker admission");
    require(filtered ? movie.buffer!=nullptr : movie.buffer==nullptr,"no unfilled public RGB");
    if(tick==2 && !filtered) {
      before_loss=lease;before_loss_pixels=lease->planes->rgb();
    }
    if(tick==3 && mode=="decode-pressure")fault_live_for_test(screen,LiveFault::pressure);
    if(tick==3 && mode=="decode-loss")fault_live_for_test(screen,LiveFault::loss);
    const auto before=live_stats(screen);
    screen.clear();screen.blit_layers();screen.show();
    const auto after=live_stats(screen);
    if(mode=="decode-display") {
      require(after.costs.download_bytes==before.costs.download_bytes && after.cpu_composites==before.cpu_composites,
        "display-only NV12 downloaded/converted CPU canvas");
      require(after.presents==before.presents+1 && after.costs.gpu_draws==before.costs.gpu_draws+1 &&
        after.costs.upload_bytes==before.costs.upload_bytes+1122,"display-only NV12 work not observed");
    }
    if(mode!="decode-display") {
      auto frame=capture_live(screen);require(frame && frame->pixels.size()==34*22,"NV12 capture");
      for(auto word:frame->pixels)for(auto offset:{16,8,0,24})rgba.put(char(word>>offset));
    }
    if(mode=="decode-expose")require(screen.get_surface()!=nullptr,"NV12 writable exposure");
    std::cout<<"NV12 tick "<<tick++<<" seek "<<seek<<" upload "<<after.costs.upload_bytes-before.costs.upload_bytes<<"\n";
  }
  if(filtered)filter.rem();
  movie.pause();
  screen.rem_layer(&movie);
  SdlScreen cpu(true);require(cpu.init(34,22,32) && cpu.add_layer(&movie),"NV12 CPU switch");
  static_cast<JSyncThread&>(movie).thread_loop();
  auto materialized=freej_engine::FrameAccess::raw_layer(movie);
  require(materialized && !materialized->planes && materialized->pixels.size()==34*22,"paused CPU switch materialized");
  if(!filtered)require(retained->pixels.empty(),"CPU switch mutated prior lease");
  require(movie.open(clip),"NV12 reopen");
  movie.pause();static_cast<JSyncThread&>(movie).thread_loop();
  require(!freej_engine::FrameAccess::raw_layer(movie) && !movie.buffer,"paused reopen exposed stale planes");
  cpu.rem_layer(&movie);movie.close();
  if(before_loss)require(before_loss->planes->rgb()==before_loss_pixels && before_loss->pixels.empty(),
    "retained plane generation changed through device loss/stop");
  if(!filtered)require(retained->planes && retained->planes->rgb().size()==34*22,
    "retained plane missing after source close");
  require(bool(rgba),"NV12 captured output");
  return 0;
}
