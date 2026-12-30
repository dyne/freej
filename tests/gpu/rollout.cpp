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
#include "gpu/record_sink.h"
#include "engine/surface_lock.h"
#include <context.h>
#include <jsparser.h>
#include <config.h>
#ifdef WITH_LUNASVG
#include "lunasvg_layer.h"
#endif
#include <sys/resource.h>
#include <cstdlib>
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
// Own one pending indexed frame at a time. This sink models callback pressure
// separately from native codec and filesystem throughput.
struct MatrixWriter final : RecordingBackend {
  bool pressure=false;
  unsigned accepted=0;
  bool preflight(const RecordingConfig&) override {return true;}
  bool open() override {return true;}
  RecordingProgress write(const RecordedFrame& frame) override {
    require(frame.stamp.frame==accepted && frame.stamp.pts==accepted,"matrix writer order");
    if(pressure && accepted%4==1)std::this_thread::sleep_for(std::chrono::milliseconds(22));
    ++accepted;
    return RecordingProgress::complete;
  }
  RecordingProgress drain() override {return RecordingProgress::complete;}
  void close() noexcept override {}
};

std::string rgba_digest(const freej_engine::FrameLease& frame) {
  require(bool(frame),"matrix validation frame");
  const auto *pixels=reinterpret_cast<const unsigned char*>(frame->pixels.data());
  std::vector<unsigned char> rgba(pixels,pixels+frame->pixels.size()*4);
  for(std::size_t offset=0;offset<rgba.size();offset+=4)std::swap(rgba[offset],rgba[offset+2]);
  return digest(rgba.data(),rgba.size());
}
int main(int argc,char** argv)try{
  const bool matrix=argc==13;
  require(argc==10||matrix,"rollout output mode scene width height warmup samples lane plugin [fps output scene-asset]");
  const unsigned fps=matrix?std::stoul(argv[10]):60;
  const std::string delivery=matrix?argv[11]:"preview";
  require((fps==30||fps==60)&&(delivery=="preview"||delivery=="export"||delivery=="combined"),"matrix cadence/output");
  const bool display=delivery!="export",write=delivery!="preview";
  const std::string mode=argv[2],scene=argv[3],lane=argv[8];
  require(mode=="off"||mode=="vulkan"||mode=="auto"||mode=="no-bridge"||(matrix&&(mode=="presentation"||mode=="unfused"||mode=="fused")),"mode");
  require(scene=="single"||scene=="moving"||scene=="tiles"||scene=="history"||scene=="mixed"||scene=="multi"||(matrix&&(scene=="svg"||scene=="procedural"||scene=="writer")),"scene");
  require(lane=="display"||lane=="complete"||lane=="validate"||lane=="stress","lane");
  const unsigned w=std::stoul(argv[4]),h=std::stoul(argv[5]),warm=std::stoul(argv[6]),samples=std::stoul(argv[7]);
  require(w>=16&&w<=3840&&h>=16&&h<=2160&&samples>0&&samples<=100000&&warm<=10000,"bounds");
  const bool gpu=mode=="vulkan"||mode=="presentation"||mode=="unfused"||mode=="fused";
  const bool validation=lane=="validate"||lane=="stress";
  const bool picture=matrix && (scene=="procedural" || scene=="single") && mode!="presentation";
  if(matrix && gpu && !display) {std::cerr<<"native offscreen export uses CPU\n";return 78;}
  if(matrix && scene=="procedural" && mode=="presentation") {
    std::cerr<<"native Picture presentation-only has no dedicated route\n";return 78;
  }
  if(scene=="svg")require(w>=32&&h>=32,"SVG matrix extent");
  if(matrix && mode=="unfused")require(setenv("FREEJ_GPU_DISABLE_FUSION","1",1)==0,"disable fusion");
  if(matrix && mode=="fused")require(unsetenv("FREEJ_GPU_DISABLE_FUSION")==0,"enable fusion");
  Json device;
  Observation observed;Decision decision{0,"off",false};
  std::string discovery="off";
  if(gpu||mode=="auto"){auto p=probe(gpu?Mode::vulkan:Mode::automatic).observation;observed=p;
    decision=select(gpu?Mode::vulkan:Mode::automatic,true,true,false,p);
    discovery=decision.reason;
    device=Json::Object{{"name",p.device_name},{"driver",p.driver_name},{"version",p.driver_version},{"info",p.driver_info},
      {"adapter",p.adapter==Adapter::software?"software":p.adapter==Adapter::hardware?"hardware":"unknown"}};
    if(gpu&&!p.draw_verified){std::cerr<<"Vulkan draw unavailable: "<<p.stage<<" "<<p.error<<'\n';return 77;}}
  if(gpu){enable_live();decision.status=0;decision.reason="live-opt-in";} // Same explicit live override as the CLI.
  std::ofstream out(argv[1]);require(bool(out),"output");
#ifdef FREEJ_FREI0R_BUNDLED
  std::unique_ptr<Context> plugin_context;
#endif
  std::shared_ptr<Freior> plugin;std::unique_ptr<FilterInstance> filter;
  if(scene=="mixed"){
#ifdef FREEJ_FREI0R_BUNDLED
    plugin_context=std::make_unique<Context>();
    require(PluggerTestAccess::bind(*plugin_context),"register fixture");
    for(auto& entry:plugin_context->plugger.mixers())if(entry.first=="test-rollout")plugin=std::dynamic_pointer_cast<Freior>(entry.second);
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
  std::unique_ptr<Context> picture_context;
  ViewPort *picture_screen=nullptr;
#ifdef WITH_LUNASVG
  std::unique_ptr<LunaSvgLayer> svg;
#else
  if(scene=="svg"){std::cerr<<"native SVG provider unavailable\n";return 78;}
#endif
  Json::Array assets;
  if(picture){
    picture_context=std::make_unique<Context>();
    // Bind Screen() to the already admitted benchmark extent. Indexed export
    // uses the same scene on a software surface with no presentation.
    auto offscreen=display?nullptr:std::make_unique<SdlScreen>(true);
    picture_screen=display?picture_context->script_screen("sdl"):offscreen.get();
    require(picture_screen && picture_screen->init(w,h,32) && picture_context->add_screen(picture_screen),
            "Picture viewport");
    offscreen.release(); // Context owns a screen once add_screen succeeds.
    picture_context->show_frame_output=[](ViewPort&){};
    const std::string configure="var matrixWidth="+std::to_string(w)+",matrixHeight="+std::to_string(h)+
      ",matrixSingle="+(scene=="single"?"true":"false")+";";
    require(picture_context->parse_js_cmd(configure.c_str()),"Picture dimensions");
    std::ifstream script(argv[12]);
    require(bool(script),"Picture workload input");
    std::ostringstream buffer;buffer<<script.rdbuf();
    const auto content=buffer.str();
    require(picture_context->parse_js_cmd(content.c_str()),"Picture workload");
    assets.emplace_back(digest(content.data(),content.size()));
  }
  for(unsigned o=0;!picture&&o<outputs;++o){
    auto screen=std::make_unique<SdlScreen>(!display);require(screen->init(w,h,32),"screen init");
    if(mode=="presentation"){
      const freej_engine::SurfaceLock lock(*screen);require(bool(lock),"explicit CPU canvas access");
    }
    for(unsigned n=0;n<((scene=="single"||scene=="svg")?1:(scene=="tiles"||scene=="history")?8:4);++n){
      bool movie=scene=="single"||scene=="svg"||scene=="writer"||((scene=="moving"||scene=="mixed"||scene=="multi")&&n<2);
      unsigned rw=movie?w:std::max(3u,(w/((scene=="tiles"||scene=="history")?2:7))|1);
      unsigned rh=movie?h:std::max(3u,(h/((scene=="tiles"||scene=="history")?2:7))|1);
      if(scene=="mixed"&&!movie){rw=std::max(8u,w/7/8*8);rh=std::max(8u,h/7/8*8);}
      auto r=std::make_unique<Raster>(n,rw,rh,movie);
      if(matrix&&scene=="single"){
        for(unsigned y=0;y<rh;++y)for(unsigned x=0;x<rw;++x)
          r->input[y*(r->input_stride/4)+x]=0xff15213c;
        r->geo.bytewidth=r->input_stride;r->filtered(r->input.data());r->geo.bytewidth=rw*4;
      }else r->publish(0);
      assets.emplace_back(digest(r->input.data(),r->input.size()*4));
      require(screen->add_layer(r.get())&&r->set_blit(movie?"SDL":"SRCALPHA"),"attach");
      rasters[o].push_back(std::move(r));
    }
#ifdef WITH_LUNASVG
    if(scene=="svg"){
      svg=std::make_unique<LunaSvgLayer>();
      require(svg->init(32,24,32)&&svg->open(argv[12]),"SVG load");
      require(screen->add_layer(svg.get())&&svg->set_blit("SRCALPHA")&&svg->start()==0,"SVG attach");
      const auto deadline=Clock::now()+std::chrono::seconds(3);
      while(!freej_gpu_test::FrameAccess::layer(*svg)){
        require(Clock::now()<deadline,"retained SVG did not publish");
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
      }
      svg->stop();
      const auto raster=freej_gpu_test::FrameAccess::layer(*svg);
      require(raster&&raster->retained_svg,"retained SVG identity");
      assets.emplace_back(digest(raster->pixels.data(),raster->pixels.size()*4));
    }
#endif
    screens.push_back(std::move(screen));
  }
  std::vector<ViewPort*> views;
  if(picture)views.push_back(picture_screen);
  else for(auto& screen:screens)views.push_back(screen.get());
  auto writer=std::make_shared<MatrixWriter>();writer->pressure=scene=="writer"&&!validation;
  RecordingSink sink;
  if(write){
    RecordingConfig config;
    config.width=w;config.height=h;config.time_base_num=1;config.time_base_den=fps;config.capacity=1;
    const auto format=views[0]->get_pixel_format();
    config.format=format==ViewPort::BGRA32?freej_engine::FrameFormat::bgra32:
      format==ViewPort::ARGB32?freej_engine::FrameFormat::argb32:freej_engine::FrameFormat::rgba32;
    require(sink.start(config,writer),"matrix writer init");
  }
  const auto period=(1000000000LL+fps/2)/fps;
  out<<Json(Json::Object{{"kind","metadata"},{"schema",1},{"mode",mode},{"scene",scene},{"lane",lane},
    {"width",int(w)},{"height",int(h)},{"warmup",int(warm)},{"samples",int(samples)},{"outputs",int(outputs)},
    {"period_ns",std::int64_t(period)},{"assets",assets},{"device",device},{"scaling","production placement; single control untransformed"},
    {"discovery_reason",discovery},{"policy_reason",decision.reason},{"policy_available",decision.available},{"scanout_latency_ns",nullptr}}).dump()<<'\n';
  Json::Array buffered;buffered.reserve(warm+samples);
  auto epoch=Clock::now();
  std::uint64_t prior_up=0,prior_down=0,prior_present=0,prior_submitted=0,prior_fences=0;
  std::int64_t measured_epoch=std::chrono::duration_cast<NS>(epoch.time_since_epoch()).count();
  const auto capture=[&](ViewPort &view){
    if(!matrix&&gpu)return capture_live(view);
    freej_gpu_test::FrameAccess::capture(view,true);
    return freej_gpu_test::FrameAccess::viewport(view);
  };
  for(unsigned tick=0;tick<warm+samples;++tick){
    const auto release=epoch+NS(period*tick);
    if(!validation&&display)std::this_thread::sleep_until(release);
    auto begin=ns(),c=cpu();
    if(picture){
      const std::string command="matrixFrame("+std::to_string(tick)+"/"+std::to_string(fps)+")";
      require(picture_context->parse_js_cmd(command.c_str()),"indexed Picture render");
      if(display)picture_screen->show();
    }
    for(unsigned o=0;!picture&&o<outputs;++o){
      auto& screen=*screens[o];auto& layers=rasters[o];
      if(lane=="stress" && tick%20==0){auto rw=w+(tick%40?8:0),rh=h+(tick%40?6:0);screen.resize(rw,rh);
        require(screen.geo.w==rw&&screen.geo.h==rh,"actual resize");
        auto prior=freej_gpu_test::FrameAccess::layer(*layers.back());require(bool(prior),"published source before detach");
        auto old=prior->source_incarnation;screen.rem_layer(layers.back().get());
        layers.back()=std::make_unique<Raster>(3,std::max(3u,(w/7)|1),std::max(3u,(h/7)|1),false);
        layers.back()->publish(tick);require(freej_gpu_test::FrameAccess::layer(*layers.back())->source_incarnation!=old,"actual reload");
        require(screen.add_layer(layers.back().get())&&layers.back()->set_blit("SRCALPHA"),"detach reload");}
      for(auto& r:layers){
        if(tick&&r->opaque&&!(matrix&&scene=="single"))r->publish(tick);
        int x=r->opaque?0:(r->id*w/5+tick*3)%w-int(r->geo.w)/4;
        int y=r->opaque?0:(r->id*h/5+tick)%h-int(r->geo.h)/4;
        r->need_crop=true;r->blitter->set_placement(SDL_Rect{x,y,int(r->geo.w),int(r->geo.h)},LayoutFit::stretch,255);
        r->rotating=false;r->antialias=false;
      }
#ifdef WITH_LUNASVG
      if(svg){
        svg->need_crop=true;
        svg->blitter->set_placement(SDL_Rect{int(tick%(w-31)),8,32,24},LayoutFit::stretch,255);
      }
#endif
      if(filter){auto& r=*layers.back();auto a=freej_gpu_test::FrameAccess::layer(r),b=freej_gpu_test::FrameAccess::layer(*layers[2]);
        Frei0rFrame sources[]={{a->pixels.data(),r.geo.w,r.geo.h},{b->pixels.data(),r.geo.w,r.geo.h}};
        auto* p=filter->process_frames_at(double(tick)/fps,sources,2);require(p,"frei0r output");r.filtered(p);}
      if(scene!="history")screen.clear();screen.blit_layers();if(display)screen.show();
    }
    const auto returned=ns(),used_cpu=cpu()-c;
    freej_engine::FrameLease written;
    if(write){
      RecordingStamp stamp;stamp.frame=tick;stamp.pts=tick;stamp.duration=1;
      require(sink.submit(stamp,{},[&]{written=capture(*views[0]);return written;})==RecordingSubmit::queued,
              "matrix recording admission");
      require(sink.poll()!=RecordingProgress::failed&&writer->accepted==tick+1,"matrix recording callback");
    }
    std::uint64_t upload=0,download=0,presents=0,bytes=0,allocations=0,queue=0;
    Json::Array hashes,reasons;std::int64_t completed=returned;std::uint64_t cpu_composites=0,gpu_draws=0;
    std::uint64_t submitted=0,fences=0,device_epoch=0,output_identity=0,upload_calls=0,upload_cache_hits=0;
    bool cpu_window=false;
    for(auto *screen:views){
      auto s=live_stats(*screen);upload+=s.costs.upload_bytes;download+=s.costs.download_bytes;presents+=s.presents;
      reasons.emplace_back(s.reason);cpu_composites+=s.cpu_composites;gpu_draws+=s.costs.gpu_draws;
      if(gpu||mode=="no-bridge")require(s.presents>0,"actual GPU presentation required");
      if(gpu){
        device_epoch=s.device_epoch;output_identity=s.output_identity;
        cpu_window=s.cpu_device;upload_calls=s.upload_calls;upload_cache_hits=s.upload_cache_hits;
        auto r=live_resources_for_test(*screen,validation||lane=="complete");
        bytes=r.bytes;allocations=r.allocations;queue=r.inflight;submitted=r.submitted;fences=r.fences;}
      completed=ns();
      if(validation){
        if(matrix){
          auto frame=written?written:capture(*screen);
          hashes.emplace_back(rgba_digest(frame));
        }else if(gpu){auto frame=capture_live(*screen);require(bool(frame),"validation capture");hashes.emplace_back(digest(frame->pixels.data(),frame->pixels.size()*4));}
        else hashes.emplace_back(digest(screen->get_surface(),screen->geo.w*screen->geo.h*4));
        download+=live_stats(*screen).costs.download_bytes-s.costs.download_bytes;
      }
    }
    const auto completion_cpu=cpu()-c;
    if(picture){
      require(picture_context->parse_js_cmd("echo('MATRIX_PICTURE:'+JSON.stringify(picture_trace()))"),
              "Picture route receipt");
    }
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
      {"peak_rss_bytes",std::int64_t(usage.ru_maxrss*1024)},{"hashes",hashes},
      {"submitted",std::int64_t(submitted>=prior_submitted?submitted-prior_submitted:submitted)},
      {"fences",std::int64_t(fences>=prior_fences?fences-prior_fences:fences)},
      {"written",write?1:0},{"cpu_window",cpu_window},{"cpu_filter_calls",filter?1:0},
      {"upload_calls",std::int64_t(upload_calls)},{"upload_cache_hits",std::int64_t(upload_cache_hits)},
      {"device_epoch",std::int64_t(device_epoch)},{"output_identity",std::int64_t(output_identity)},
      {"elapsed_ns",completed-measured_epoch}};
    if(lane=="stress")out<<sample.dump()<<'\n';else buffered.push_back(std::move(sample));
    prior_up=upload;prior_down=download;prior_present=presents;prior_submitted=submitted;prior_fences=fences;
    // Reset cadence at the warmup boundary, avoiding cold setup debt.
    if(tick+1==warm){
      const auto current=Clock::now();
      epoch=current-NS(period*(tick+1));
      measured_epoch=std::chrono::duration_cast<NS>(current.time_since_epoch()).count();
    }
  }
  if(write)require(sink.finish()==RecordingProgress::complete,"matrix writer drain");
#ifdef WITH_LUNASVG
  if(svg)screens[0]->rem_layer(svg.get());
#endif
  for(auto& sample:buffered)out<<sample.dump()<<'\n';
  for(unsigned o=0;o<outputs;++o)for(auto& r:rasters[o])screens[o]->rem_layer(r.get());
  require(bool(out),"sample write");return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<": "<<SDL_GetError()<<'\n';return 1;}
