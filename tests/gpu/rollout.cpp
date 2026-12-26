// Bounded native benchmark. Validation/readback is a separate invocation.
#include "gpu/live.h"
#include "gpu/device_probe.h"
#include "replay_fixture.h"
#include <sdl_screen.h>
#include <blitter.h>
#include <closure.h>
#include <frei0r_freej.h>
#include <filter_instance.h>
#include "editor/media.h"
#include <sys/resource.h>
#include <time.h>
#include <chrono>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <thread>
#include <unistd.h>
#ifdef FREEJ_FREI0R_BUNDLED
#include <context.h>
#include <frei0r/bundle.h>
extern "C" const f0r_plugin_descriptor_t freej_rollout_fixture;
struct PluggerTestAccess {static bool bind(Context& c){return c.plugger.register_builtin(&c,&freej_rollout_fixture);}};
#endif
using namespace freej_gpu;
using freej_gpu_test::require;
using freej_gpu_test::Json;
using Clock=std::chrono::steady_clock;
using NS=std::chrono::nanoseconds;
static std::int64_t ns(){return std::chrono::duration_cast<NS>(Clock::now().time_since_epoch()).count();}
static std::int64_t cpu(){timespec t{};require(clock_gettime(CLOCK_PROCESS_CPUTIME_ID,&t)==0,"CPU clock");return t.tv_sec*1000000000LL+t.tv_nsec;}
static std::string digest(const void* data,std::size_t bytes){
  return freej_edit::digest_bytes(static_cast<const std::uint8_t*>(data),bytes);
}
struct Raster:freej_gpu_test::Tile {
  using Tile::Tile;
  void filtered(void* p){publish_frame(p);}
};
int main(int argc,char** argv)try{
  require(argc==10,"rollout output mode scene width height warmup samples display|validate|stress plugin");
  const std::string mode=argv[2],scene=argv[3],lane=argv[8];
  require(mode=="off"||mode=="vulkan"||mode=="auto"||mode=="no-bridge","mode");
  require(scene=="single"||scene=="moving"||scene=="tiles"||scene=="history"||scene=="mixed"||scene=="multi","scene");
  require(lane=="display"||lane=="complete"||lane=="validate"||lane=="stress","lane");
  const unsigned w=std::stoul(argv[4]),h=std::stoul(argv[5]),warm=std::stoul(argv[6]),samples=std::stoul(argv[7]);
  require(w>=16&&w<=3840&&h>=16&&h<=2160&&samples>0&&samples<=100000&&warm<=10000,"bounds");
  const bool gpu=mode=="vulkan",validation=lane=="validate"||lane=="stress";
  Json device;
  Observation observed;Decision decision{0,"off",false};
  std::string discovery="off";
  if(gpu||mode=="auto"){auto p=probe(gpu?Mode::vulkan:Mode::automatic).observation;observed=p;
    decision=select(gpu?Mode::vulkan:Mode::automatic,true,true,false,p);
    discovery=decision.reason;
    device=Json::Object{{"name",p.device_name},{"driver",p.driver_name},{"version",p.driver_version},{"info",p.driver_info},
      {"adapter",p.adapter==Adapter::software?"software":p.adapter==Adapter::hardware?"hardware":"unknown"}};
    if(gpu&&!p.draw_verified)return 77;}
  if(gpu){enable_live();decision.status=0;decision.reason="live-opt-in";} // Same explicit live override as the CLI.
  std::ofstream out(argv[1]);require(bool(out),"output");
  std::shared_ptr<Freior> plugin;std::unique_ptr<FilterInstance> filter;
#ifdef FREEJ_FREI0R_BUNDLED
  Context context;
#endif
  if(scene=="mixed"){
#ifdef FREEJ_FREI0R_BUNDLED
    require(PluggerTestAccess::bind(context),"register fixture");
    for(auto& entry:context.plugger.mixers())if(entry.first=="test-rollout")plugin=std::dynamic_pointer_cast<Freior>(entry.second);
    require(bool(plugin),"builtin fixture");
#else
    plugin=std::make_shared<Freior>();std::string path=argv[9];require(plugin->open(path.data()),"real frei0r fixture");
#endif
    filter=std::make_unique<FilterInstance>(plugin.get());require(filter->prepare_frame(std::max(8u,w/7/8*8),std::max(8u,h/7/8*8)),"frei0r size");
  }
  // Screens outlive their lists. Layers are detached before either is destroyed.
  const unsigned outputs=scene=="multi"?2:1;
  std::vector<std::unique_ptr<SdlScreen>> screens;
  std::vector<std::vector<std::unique_ptr<Raster>>> rasters(outputs);
  Json::Array assets;
  for(unsigned o=0;o<outputs;++o){
    auto screen=std::make_unique<SdlScreen>();require(screen->init(w,h,32),"screen init");
    for(unsigned n=0;n<(scene=="single"?1:(scene=="tiles"||scene=="history")?8:4);++n){
      bool movie=scene=="single"||((scene=="moving"||scene=="mixed"||scene=="multi")&&n<2);
      unsigned rw=movie?w:std::max(3u,(w/((scene=="tiles"||scene=="history")?2:7))|1);
      unsigned rh=movie?h:std::max(3u,(h/((scene=="tiles"||scene=="history")?2:7))|1);
      if(scene=="mixed"&&!movie){rw=std::max(8u,w/7/8*8);rh=std::max(8u,h/7/8*8);}
      auto r=std::make_unique<Raster>(n,rw,rh,movie);r->publish(0);
      assets.emplace_back(digest(r->input.data(),r->input.size()*4));
      require(screen->add_layer(r.get())&&r->set_blit(movie?"SDL":"SRCALPHA"),"attach");
      rasters[o].push_back(std::move(r));
    }screens.push_back(std::move(screen));
  }
  out<<Json(Json::Object{{"kind","metadata"},{"schema",1},{"mode",mode},{"scene",scene},{"lane",lane},
    {"width",int(w)},{"height",int(h)},{"warmup",int(warm)},{"samples",int(samples)},{"outputs",int(outputs)},
    {"period_ns",16666667},{"assets",assets},{"device",device},{"scaling","production placement; single control untransformed"},
    {"discovery_reason",discovery},{"policy_reason",decision.reason},{"policy_available",decision.available},{"scanout_latency_ns",nullptr}}).dump()<<'\n';
  constexpr std::int64_t period=16666667;
  Json::Array buffered;buffered.reserve(warm+samples);
  auto epoch=Clock::now();std::uint64_t prior_up=0,prior_down=0,prior_present=0;
  for(unsigned tick=0;tick<warm+samples;++tick){
    const auto release=epoch+NS(period*tick);
    if(!validation)std::this_thread::sleep_until(release);
    auto begin=ns(),c=cpu();
    for(unsigned o=0;o<outputs;++o){
      auto& screen=*screens[o];auto& layers=rasters[o];
      if(lane=="stress" && tick%20==0){auto rw=w+(tick%40?8:0),rh=h+(tick%40?6:0);screen.resize(rw,rh);
        require(screen.geo.w==rw&&screen.geo.h==rh,"actual resize");
        auto prior=freej_gpu_test::FrameAccess::layer(*layers.back());require(bool(prior),"published source before detach");
        auto old=prior->source_incarnation;screen.rem_layer(layers.back().get());
        layers.back()=std::make_unique<Raster>(3,std::max(3u,(w/7)|1),std::max(3u,(h/7)|1),false);
        layers.back()->publish(tick);require(freej_gpu_test::FrameAccess::layer(*layers.back())->source_incarnation!=old,"actual reload");
        require(screen.add_layer(layers.back().get())&&layers.back()->set_blit("SRCALPHA"),"detach reload");}
      for(auto& r:layers){
        if(tick&&r->opaque)r->publish(tick);
        int x=r->opaque?0:(r->id*w/5+tick*3)%w-int(r->geo.w)/4;
        int y=r->opaque?0:(r->id*h/5+tick)%h-int(r->geo.h)/4;
        r->need_crop=true;r->blitter->set_placement(SDL_Rect{x,y,int(r->geo.w),int(r->geo.h)},LayoutFit::stretch,255);
        r->rotating=false;r->antialias=false;
      }
      if(filter){auto& r=*layers.back();auto a=freej_gpu_test::FrameAccess::layer(r),b=freej_gpu_test::FrameAccess::layer(*layers[2]);
        Frei0rFrame sources[]={{a->pixels.data(),r.geo.w,r.geo.h},{b->pixels.data(),r.geo.w,r.geo.h}};
        auto* p=filter->process_frames_at(tick/60.,sources,2);require(p,"frei0r output");r.filtered(p);}
      if(scene!="history")screen.clear();screen.blit_layers();screen.show();
    }
    const auto returned=ns(),used_cpu=cpu()-c;std::uint64_t upload=0,download=0,presents=0,bytes=0,allocations=0,queue=0;
    Json::Array hashes,reasons;std::int64_t completed=returned;std::uint64_t cpu_composites=0,gpu_draws=0;
    for(auto& screen:screens){
      auto s=live_stats(*screen);upload+=s.costs.upload_bytes;download+=s.costs.download_bytes;presents+=s.presents;
      reasons.emplace_back(s.reason);cpu_composites+=s.cpu_composites;gpu_draws+=s.costs.gpu_draws;
      if(gpu||mode=="no-bridge")require(s.presents>0,"actual GPU presentation required");
      if(gpu){auto r=live_resources_for_test(*screen,validation||lane=="complete");bytes=r.bytes;allocations=r.allocations;queue=r.inflight;}
      completed=ns();
      if(validation){
        if(gpu){auto frame=capture_live(*screen);require(bool(frame),"validation capture");hashes.emplace_back(digest(frame->pixels.data(),frame->pixels.size()*4));}
        else hashes.emplace_back(digest(screen->get_surface(),screen->geo.w*screen->geo.h*4));
        download+=live_stats(*screen).costs.download_bytes-s.costs.download_bytes;
      }
    }
    const auto completion_cpu=cpu()-c;
    rusage usage{};require(getrusage(RUSAGE_SELF,&usage)==0,"RSS");
    std::ifstream resident("/proc/self/statm");std::uint64_t total_pages=0,rss_pages=0;resident>>total_pages>>rss_pages;
    Json sample=Json::Object{{"kind",tick<warm?"warmup":"measured"},{"tick",int(tick)},
      {"release_ns",std::int64_t(std::chrono::duration_cast<NS>(release.time_since_epoch()).count())},
      {"begin_ns",begin},{"return_ns",returned},{"observed_ns",completed},{"cpu_ns",lane=="complete"?completion_cpu:used_cpu},
      {"work_ns",returned-begin},{"completion_ns",lane=="display"?Json(nullptr):Json(completed-begin)},
      {"release_to_completion_ns",lane=="display"?Json(nullptr):Json(completed-std::chrono::duration_cast<NS>(release.time_since_epoch()).count())},
      {"release_to_return_ns",returned-std::chrono::duration_cast<NS>(release.time_since_epoch()).count()},
      {"miss",(lane=="complete"?completed:returned)>std::chrono::duration_cast<NS>(release.time_since_epoch()).count()+period},
      {"upload_bytes",std::int64_t(upload-prior_up)},{"download_bytes",std::int64_t(download-prior_down)},
      {"presents",std::int64_t(presents-prior_present)},{"device_bytes",std::int64_t(bytes)},
      {"device_allocations",std::int64_t(allocations)},{"queue_depth",std::int64_t(queue)},
      {"cpu_composites",std::int64_t(cpu_composites)},{"gpu_draws",std::int64_t(gpu_draws)},{"fallback_reasons",reasons},
      {"rss_bytes",resident?Json(std::int64_t(rss_pages*sysconf(_SC_PAGESIZE))):Json(nullptr)},
      {"peak_rss_bytes",std::int64_t(usage.ru_maxrss*1024)},{"hashes",hashes}};
    if(lane=="stress")out<<sample.dump()<<'\n';else buffered.push_back(std::move(sample));
    prior_up=upload;prior_down=download;prior_present=presents;
    // Reset cadence at the warmup boundary, avoiding cold setup debt.
    if(tick+1==warm)epoch=Clock::now()-NS(period*(tick+1));
  }
  for(auto& sample:buffered)out<<sample.dump()<<'\n';
  for(unsigned o=0;o<outputs;++o)for(auto& r:rasters[o])screens[o]->rem_layer(r.get());
  require(bool(out),"sample write");return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<": "<<SDL_GetError()<<'\n';return 1;}
