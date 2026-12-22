#include "replay_fixture.h"
#include "engine/surface_lock.h"
#include <context.h>
#include <controller.h>
#include <jsparser.h>
#include <sdl_screen.h>
#include <fstream>
#include <future>
#include <iostream>
#include <thread>
#ifdef FREEJ_PICTURE_GPU
#include "gpu/live.h"
#endif
using freej_gpu_test::require;
namespace {
struct FrozenTile final:freej_gpu_test::Tile {
  using Tile::Tile;
  void *feed()override{throw std::logic_error("ordinary source must not be evaluated again");}
};
struct RawSource final:Layer {
  std::shared_ptr<std::vector<std::uint32_t>> bytes;
  explicit RawSource(std::shared_ptr<std::vector<std::uint32_t>> data):bytes(std::move(data)) {
    geo.init(256,256,32);opened=true;buffer=bytes->data();set_name("raw-budget");
  }
  void *feed()override{throw std::logic_error("raw source must not be evaluated again");}
};
std::promise<void> entered,release;
bool gate(JSContext *cx,unsigned argc,JS::Value *vp) {
  entered.set_value();release.get_future().wait();
  JS::CallArgsFromVp(argc,vp).rval().setUndefined();return true;
}
void write(const std::string &path,freej_engine::FrameLease frame) {
  require(bool(frame),"immutable observation");
  std::ofstream out(path,std::ios::binary);
  out.write(reinterpret_cast<const char*>(frame->pixels.data()),frame->pixels.size()*4);
  require(bool(out),"observation write");
}
freej_engine::FrameLease capture(ViewPort &screen) {
  freej_engine::FrameAccess::capture(screen,true);
  return freej_engine::FrameAccess::viewport(screen);
}
}
int main(int argc,char **argv)try {
  require(argc==4,"picture observation script, output, mode");
  const std::string mode=argv[3],path=argv[2];
#ifdef FREEJ_PICTURE_GPU
  if(mode=="auto-loss" || mode=="auto-loss-observed")freej_gpu::enable_auto_live_for_test();else freej_gpu::enable_live();
#endif
  Context context;
  auto *screen=context.script_screen("sdl");
  require(screen && screen->init(32,16,32) && context.add_screen(screen),"picture observation viewport");
  freej_gpu_test::Tile tile(2,16,8,false);
  if(mode!="empty") {
    require(screen->add_layer(&tile),"partial ordinary layer");tile.publish(3);
    tile.geo.x=7;tile.geo.y=3;tile.need_crop=true;
    // Non-idempotent source alpha blending discriminates duplicate retirement
    // compositions; SDL copy also retains RGB beneath alpha zero in source mode.
    require(tile.set_blit(mode=="source" || mode=="worker-source"?"SDL":"SRCALPHA"),"ordinary blit");
  }
  std::vector<std::unique_ptr<FrozenTile>> broad;
  if(mode=="broad-source" || mode=="broad-worker-source" || mode=="broad-retire") {
    for(unsigned n=0;n<256;++n) {
      auto layer=std::make_unique<FrozenTile>(int(n)+4,n==255?8:16,8,false);
      require(screen->add_layer(layer.get()),"broad ordinary layer");layer->publish(3);
      layer->geo.x=n==255?18:7;layer->geo.y=n==255?6:3;layer->need_crop=true;
      require(layer->set_blit("SRCALPHA"),"broad non-idempotent ordinary blit");
      broad.push_back(std::move(layer));
    }
    require(screen->layers.len()==257,"cross the CPU batching boundary");
  }
  std::vector<std::unique_ptr<RawSource>> raw;
  auto tick=[&](bool clear){if(clear)screen->clear();screen->blit_layers();screen->show();};
  // Independent ordinary oracle, composed once from blank before the override.
  tick(true);write(path+".ordinary",capture(*screen));
#ifdef FREEJ_PICTURE_GPU
  const auto baseline=freej_gpu::live_stats(*screen);
  const auto resource_before=freej_gpu::live_resources_for_test(*screen,true);
#endif
  ShowId show=0;
  if(mode=="worker" || mode=="worker-source" || mode=="worker-resize" || mode=="broad-worker-source") {
    std::thread worker([&]{show=context.js->open_show(argv[1]);});worker.join();
  } else show=context.js->open_show(argv[1]);
  require(show && context.quit,"picture observation show");
  if(mode=="raw-budget") {
    // Shared borrowed pixels make the input small; each immutable raw snapshot
    // is still charged once, so 257 copies exceed the aggregate 64 MiB bound.
    auto bytes=std::make_shared<std::vector<std::uint32_t>>(256*256,0xff334466);
    for(unsigned n=0;n<256;++n) {
      auto layer=std::make_unique<RawSource>(bytes);
      require(screen->add_layer(layer.get()) && layer->set_blit("SDL"),"aggregate raw-copy input");
      raw.push_back(std::move(layer));
    }
    context.quit=false;
    require(context.js->open_show((std::string(argv[1])+".raw-budget-allowed.js").c_str()) && context.quit,"raw-copy budget exact boundary");
    auto last=std::make_unique<RawSource>(bytes);require(screen->add_layer(last.get()) && last->set_blit("SDL"),"raw-copy budget excess");raw.push_back(std::move(last));
    context.quit=false;
    require(context.js->open_show((std::string(argv[1])+".raw-budget.js").c_str()) && context.quit,"raw-copy budget rejection");
  }
  if(mode=="unload" || mode=="reload") {
    require(context.js->unload_show(show),"retire rooted execution before GC");
    if(mode=="reload") {tick(false);write(path+".unloaded",capture(*screen));context.quit=false;show=context.js->open_show(argv[1]);require(show && context.quit,"reload picture show");}
  }
  if(mode=="expose" || mode=="expose-dispose") {
    {const freej_engine::SurfaceLock display(*screen);require(bool(display),"expose graph CPU surface");require(screen->get_surface(),"graph surface");}
    write(path+".exposed",capture(*screen));
    if(mode=="expose-dispose")require(context.js->unload_show(show),"dispose exposed graph execution");
  }
  if(mode=="resize" || mode=="worker-resize") {screen->resize(40,24);screen->resize(32,16);}
#ifdef FREEJ_PICTURE_GPU
  if(mode.rfind("fault-",0)==0) {
    auto fault=mode=="fault-admission"?freej_gpu::LiveFault::graph_admission:
      mode=="fault-trace"?freej_gpu::LiveFault::graph_trace:freej_gpu::LiveFault::graph_commit;
    freej_gpu::fault_live_for_test(*screen,fault);
    context.quit=false;require(context.js->open_show((std::string(argv[1])+".replace.js").c_str()) && context.quit,"caught replacement failure");
  }
  if(mode=="device-loss" || mode=="auto-loss" || mode=="auto-loss-observed") {
    if(mode=="auto-loss-observed")write(path+".observed",capture(*screen));
    freej_gpu::fault_live_for_test(*screen,freej_gpu::LiveFault::present_loss);
    screen->show();
    if(mode=="device-loss") {
      bool refused=false;try{(void)capture(*screen);}catch(...){refused=true;}
      const auto lost=freej_gpu::live_resources_for_test(*screen,true);
      require(refused && lost.inflight==0 && lost.bytes==0,"lost GPU image refused and handles retired");
      std::ofstream(path+".json")<<"{\"refused\":true,\"live\":0,\"bytes\":0}\n";
      if(tile.screen)screen->rem_layer(&tile);return 0;
    }
    write(path,capture(*screen));
    const auto lost=freej_gpu::live_resources_for_test(*screen,true);
    require(lost.inflight==0 && lost.bytes==0,"automatic loss retires all GPU handles");
    std::ofstream(path+".json")<<"{\"cpuDevice\":true,\"live\":0,\"bytes\":0}\n";
    if(tile.screen)screen->rem_layer(&tile);return 0;
  }
  if(mode=="cpu-budget" || mode=="cpu-reservation" || mode=="cpu-budget-retire") {
    freej_gpu::fault_live_for_test(*screen,mode=="cpu-reservation"?freej_gpu::LiveFault::graph_reservation:freej_gpu::LiveFault::graph_upload_budget);
    context.quit=false;ShowId replacement=0;
    std::thread worker([&]{replacement=context.js->open_show((std::string(argv[1])+".replace.js").c_str());});worker.join();
    require(replacement && context.quit,"queued CPU replacement");
    if(mode=="cpu-budget-retire") {tick(false);write(path+".fallback",capture(*screen));require(context.js->unload_show(replacement),"retire CPU fallback override");}
  }
  std::unique_ptr<SdlScreen> peer;
  if(mode=="busy-recovery") {
    peer=std::make_unique<SdlScreen>();require(peer->init(8,8,32),"shared output for busy admission");
    freej_gpu::hold_live_output_for_test(*screen,true);
    context.quit=false;require(context.js->open_show((std::string(argv[1])+".retire.js").c_str()),"retire old override for ordinary busy tick");
    screen->blit_layers();screen->blit_layers();
    require(freej_gpu::live_stats(*screen).reason=="output-busy","ordinary frozen frame is genuinely busy");
    freej_gpu::hold_live_output_for_test(*screen,false);
    (void)freej_gpu::live_resources_for_test(*screen,true);
    require(context.js->open_show((std::string(argv[1])+".newer.js").c_str()),"publish over stale ordinary recovery");
  }
  if(mode=="busy-replace") {
    freej_gpu::hold_live_output_for_test(*screen,true);
    // Two output slots: retain the override and fill the other before a worker
    // queues its CPU result, then let a newer native publication supersede it.
    context.quit=false;
    std::thread worker([&]{require(context.js->open_show((std::string(argv[1])+".replace.js").c_str()),"worker replacement");});worker.join();
    freej_gpu::hold_live_output_for_test(*screen,false);
    require(context.js->open_show((std::string(argv[1])+".newer.js").c_str()),"new native publication");
  }
#endif
  if(mode=="stop") {
    require(context.parse_js_cmd("if(!register_controller(new TriggerController()))throw Error('stop listener');"),"console stop realm");
    auto *listener=context.controllers.begin()->listeners.begin();
    require(listener,"stop listener");
    context.js->with_owner([&]{
      auto *cx=listener->context();JSAutoRealm realm(cx,listener->object());
      JS::RootedObject global(cx,JS::CurrentGlobalOrNull(cx));
      require(JS_DefineFunction(cx,global,"observeStopGate",gate,0,0),"stop gate");
    });
    auto ready=entered.get_future();int result=-1;
    std::thread worker([&]{result=context.parse_js_cmd("observeStopGate();for(var i=0;i<100000;++i){}");});
    const bool waiting=ready.wait_for(std::chrono::seconds(5))==std::future_status::ready;
    if(waiting)context.js->stop();release.set_value();worker.join();
    require(waiting && result==0,"threaded JS stop joined and aborted");
    require(context.js->unload_show(show),"retire stopped picture show");
  }
#ifdef FREEJ_PICTURE_GPU
  const auto before=freej_gpu::live_resources_for_test(*screen,true);
  const auto published=freej_gpu::live_stats(*screen);
#endif
  tick(mode=="clear");
  auto frame=capture(*screen);write(path,frame);
#ifdef FREEJ_PICTURE_GPU
  const auto observed=freej_gpu::live_stats(*screen);
  const auto resources=freej_gpu::live_resources_for_test(*screen,true);
  require(resources.inflight==(observed.cpu_device?0:1),"committed canvas only, no graph parent leaks");
  require(observed.presents>baseline.presents,"production visible GPU presentation");
  freej_edit::Json record=freej_edit::Json::Object{
    {"cpuDevice",observed.cpu_device},{"reason",observed.reason},{"baselineDownloads",std::int64_t(resource_before.downloads)},{"beforeDownloads",std::int64_t(before.downloads)},
    {"afterDownloads",std::int64_t(resources.downloads)},{"downloadBytes",std::int64_t(resources.download_bytes-before.download_bytes)},
    {"cancelled",std::int64_t(resources.cancelled)},{"submitted",std::int64_t(resources.submitted)},
    {"presents",std::int64_t(observed.presents-baseline.presents)},
    {"cpuBefore",std::int64_t(published.cpu_composites)},{"cpuAfter",std::int64_t(observed.cpu_composites)},
    {"live",std::int64_t(resources.inflight)},{"bytes",std::int64_t(resources.bytes)}};
  std::ofstream(path+".json")<<record.dump()<<'\n';
#else
  std::ofstream(path+".json")<<"{\"cpu\":true}\n";
#endif
  for(auto &layer:broad)screen->rem_layer(layer.get());
  for(auto &layer:raw)screen->rem_layer(layer.get());
  if(tile.screen)screen->rem_layer(&tile);
  return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
