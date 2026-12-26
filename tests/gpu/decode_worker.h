#pragma once
#include <video_layer.h>
#include <filter_instance.h>
#include "engine/plane_access.h"
inline int decode_worker(const char *destination,const char *clip,const std::string &mode) {
  if(mode=="decode-loss")enable_auto_live_for_test();
  else enable_live();
  SdlScreen screen;require(screen.init(34,22,32),"NV12 live screen");
  VideoLayer movie;require(movie.open(clip),"NV12 live input");
  require(screen.add_layer(&movie) && movie.set_blit("SDL"),"NV12 attach");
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
