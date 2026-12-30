#include "gpu/history.h"
#include "replay_fixture.h"
#include <blitter.h>
#include <sdl_screen.h>
#include <mixer.h>
#include <fastmemcpy.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>

using namespace freej_gpu;
using freej_gpu_test::require;
using freej_edit::Json;
namespace {
struct Tile:freej_gpu_test::Tile {using freej_gpu_test::Tile::Tile;using Layer::publish_frame;};
struct Fixture {
  std::unique_ptr<SdlScreen> screen;
  Tile tile{1,7,5,false};
  freej_engine::FrameStore pictures,cpu_outputs;
  std::shared_ptr<int> picture_owner;
  unsigned productions=0;
  Fixture(){resize(17,11);}
  ~Fixture(){screen->rem_layer(&tile);}
  void resize(unsigned w,unsigned h) {
    const bool active=tile.active;
    if(screen)screen->rem_layer(&tile);
    screen=std::make_unique<SdlScreen>(true);require(screen->init(w,h,32),"CPU viewport");
    require(screen->add_layer(&tile),"CPU attach");screen->clear();
    tile.active=active;
  }
  CanvasInput input(unsigned tick,std::uint64_t epoch,unsigned w,unsigned h,bool active,bool clear,bool picture=false,const char *mode="SRCALPHA") {
    tile.active=active;tile.publish(tick);++productions;
    require(tile.set_blit(mode),"CPU mode");tile.need_crop=true;
    tile.blitter->set_placement(SDL_Rect{int(tick*3%w)-3,int(tick*2%h)-2,7,5},LayoutFit::stretch,255);
    CanvasInput in;in.width=w;in.height=h;in.clear=clear;in.timestamp=std::chrono::nanoseconds(tick*40000000ULL);
    in.draws=freeze_layers(*screen,epoch);
    if(picture) {
      std::vector<std::uint32_t> words(w*h);
      for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)
        words[y*w+x]=(((x+y)%3?127u:0u)<<24)|((x*13+17)<<16)|((y*19+31)<<8)|71u;
      words[0]=0x00ff0000;
      pictures.publish(pictures.prepare(words.data(),{w,h,w*4,freej_engine::FrameFormat::rgba32}));in.picture=pictures.acquire();
    }
    return in;
  }
  void commit(const CanvasInput &in,bool forced_reset=false) {
    if(screen->geo.w!=in.width || screen->geo.h!=in.height) {
      resize(in.width,in.height);require(tile.set_blit(in.draws.empty()?"SRCALPHA":in.draws[0].blit_name.c_str()),"resize mode");
      if(!in.draws.empty()) {
        // ViewPort::rem_layer clears its publication. Restore the already
        // settled lease on the fresh CPU viewport without calling the producer.
        const auto &frame=in.draws[0].frame;
        tile.geo.bytewidth=frame->layout.stride_bytes;
        tile.publish_frame(const_cast<std::uint32_t*>(frame->pixels.data()));
        const auto &p=in.draws[0].placement;
        tile.blitter->set_placement(SDL_Rect{p.x,p.y,p.width,p.height},static_cast<LayoutFit>(p.fit),p.opacity);
      }
      tile.need_crop=true;
    }
    if(in.clear || forced_reset)screen->clear();
    if(in.picture) {
      picture_owner=std::make_shared<int>(1);
      require(screen->picture_frame(in.picture->pixels,in.width,in.height,picture_owner.get(),picture_owner),"CPU Picture override");
    } else {
      // Exercise actual owner expiry, rather than only an explicit empty sample.
      picture_owner.reset();
    }
    screen->blit_layers();
  }
  freej_engine::FrameLease frame(std::chrono::nanoseconds timestamp={}) {
    auto f=cpu_outputs.prepare(screen->get_surface(),{screen->geo.w,screen->geo.h,std::size_t(screen->sdl_screen->pitch),freej_engine::FrameFormat::rgba32});
    require(bool(f),"CPU frame freeze");cpu_outputs.publish(f);f->timestamp=timestamp;return cpu_outputs.acquire();
  }
};
std::vector<unsigned char> bytes(const freej_engine::FrameLease &frame) {
  std::vector<unsigned char> out;
  for(auto word:frame->pixels)out.insert(out.end(),{static_cast<unsigned char>(word>>16),static_cast<unsigned char>(word>>8),
    static_cast<unsigned char>(word),static_cast<unsigned char>(word>>24)});
  return out;
}
}
int main(int argc,char **argv) {
  if(argc!=3)return 2;
  try {
    const std::filesystem::path output(argv[1]);std::filesystem::create_directories(output);
    const std::string mode=argv[2];const bool validation=mode!="display",negative=mode=="clear";
    find_best_memcpy();DeviceOwner owner;auto observed=owner.start(Mode::vulkan);
    if(owner.state()!=DeviceState::ready)return observed.state==ProbeState::no_device || observed.state==ProbeState::missing_loader?77:1;
    Fixture cpu;unsigned warning_count=0;Json::Array warnings;
    const auto started=std::chrono::steady_clock::now();Json device_info;
    owner.operate(owner.generation(),[&](auto *device) {
      const auto props=SDL_GetGPUDeviceProperties(device);
      device_info=Json::Object{{"driver",SDL_GetGPUDeviceDriver(device)},
        {"device",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_NAME_STRING,"unknown")},
        {"driverName",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING,"unknown")}};
    });
    const auto settle=[&] {
      require(owner.operate(owner.generation(),[&](auto*){auto &pool=owner.resources(owner.generation());require(pool.drain(),"test fence settle");pool.poll();}),"native test settle");
    };
    HistoryCanvas history(owner,1,[&](const char *why){++warning_count;warnings.emplace_back(why);std::cerr<<"operator-warning: "<<why<<'\n';});
    std::ofstream cpu_stream(output/"frames.cpu",std::ios::binary),gpu_stream(output/"frames.rgba",std::ios::binary);
    Json::Array frames,events;unsigned captured=0;std::uint64_t offset=0,display_bytes=0;
    std::chrono::nanoseconds expected_timestamp{};
    freej_engine::FrameLease previous_observation;
    std::uint64_t observed_revision=0;
    const auto sample=[&](const char *label) {
      require(history.width()==cpu.screen->geo.w && history.height()==cpu.screen->geo.h,"committed extent");
      if(!validation)return;
      auto actual=history.capture(bool(history.committed()),bool(history.committed()));
      require(bool(actual),"explicit validation readback");
      if(history.committed()) {
        require(history.capture(true,true)==actual,"reuse the exact observed GPU lease");
        require((actual==previous_observation)==(history.revision()==observed_revision),
          "reuse a GPU observation only within its committed revision");
        require(!history.retained_cpu(),"forced observations must not reserve recovery");
        previous_observation=actual;
        observed_revision=history.revision();
      }else require(!history.capture(true,true),"a CPU revision has no GPU observation");
      require(actual->timestamp==expected_timestamp,"offscreen output timestamp");
      auto expected=cpu.frame();const auto a=bytes(actual),b=bytes(expected);require(a.size()==b.size(),"capture extent");
      unsigned mismatch=0,maxdiff=0,first=0;
      for(unsigned i=0;i<a.size();++i)if(a[i]!=b[i]) {
        if(!mismatch)first=i;++mismatch;maxdiff=std::max(maxdiff,unsigned(std::abs(int(a[i])-b[i])));
      }
      cpu_stream.write(reinterpret_cast<const char*>(b.data()),b.size());gpu_stream.write(reinterpret_cast<const char*>(a.data()),a.size());
      frames.emplace_back(Json::Object{{"name",label},{"offset",std::int64_t(offset)},{"bytes",int(a.size())},
        {"width",int(history.width())},{"height",int(history.height())},{"revision",std::int64_t(history.revision())},
        {"productions",int(cpu.productions)},{"picture",history.picture_presented()},{"mismatches",int(mismatch)},
        {"maxDifference",int(maxdiff)},{"firstX",int(first/4%history.width())},{"firstY",int(first/4/history.width())},{"firstChannel",int(first%4)}});
      offset+=a.size();++captured;
    };
    const auto run=[&](CanvasInput in,const char *label,bool forced_reset=false) {
      auto gpu=in;if(negative && !in.clear)gpu.clear=true;
      // Pool counters belong to one device epoch. Establish the fresh pool
      // after retry before taking the baseline, rather than compare old stats.
      owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation());});
      const auto before=owner.resource_stats().download_bytes;
      require(history.begin(gpu),history.reason());require(history.submit(),history.reason());
      require(owner.resource_stats().download_bytes==before,"display submission downloaded pixels");
      settle(); // Test-only deterministic pacing; production admission never waits.
      require(history.timestamp()==in.timestamp,"committed GPU timestamp");
      cpu.commit(in,forced_reset);expected_timestamp=in.timestamp;sample(label);
    };
    for(unsigned tick=0;tick<=6;++tick) {
      auto in=cpu.input(tick,owner.generation(),17,11,tick!=0 && tick!=4,tick==3,tick>=5);
      const std::string label="ordinary-"+std::to_string(tick);run(in,label.c_str());
    }
    if(!negative) {
      const auto old_revision=history.revision();
      auto departure=cpu.input(7,owner.generation(),17,11,true,false);
      require(history.begin(departure) && history.abort(),"abort Picture departure");
      require(history.revision()==old_revision && history.picture_presented(),"abort published Picture departure");sample("aborted-departure");
      owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation()).abort_submissions_for_test(2);});
      for(unsigned tick:{8u,9u}) {
        auto in=cpu.input(tick,owner.generation(),tick==9?21:17,tick==9?13:11,true,false);
        require(history.begin(in) && !history.submit(),"injected recoverable submission");
        require(owner.state()==DeviceState::ready && history.revision()==old_revision && history.width()==17 &&
          history.height()==11 && history.picture_presented() && warning_count==0,"failed frame changed committed state");
        sample(tick==8?"failed-departure":"failed-resize");
      }
      run(cpu.input(10,owner.generation(),17,11,true,false),"next-success-after-two-failures");
      run(cpu.input(11,owner.generation(),21,13,true,false),"accepted-resize");
      run(cpu.input(12,owner.generation(),21,13,false,true),"empty-clear");
      run(cpu.input(13,owner.generation(),21,13,true,false),"moving-no-clear");
      display_bytes=history.costs().download_bytes;
      if(!validation)require(display_bytes==0,"ordinary display frames have downloads");
      for(unsigned tick:{14u,15u}) {
        auto in=cpu.input(tick,owner.generation(),21,13,true,false,false,"XOR");
        const auto revision=history.revision(),before=history.costs().download_bytes;
        require(!history.begin(in) && history.revision()==revision,"unsupported operation mutated history");
        auto base=history.cpu_base(in),again=history.cpu_base(in);
        require(base && base==again && bytes(base)==bytes(cpu.frame()),"CPU transition base/cache");
        require(base->timestamp==expected_timestamp,"CPU base timestamp");
        if(!validation)require(history.costs().download_bytes-before==(tick==14?21*13*4:0),"CPU transition downloaded more than once");
        cpu.commit(in);require(history.commit_cpu(cpu.frame(in.timestamp)),"CPU output commit");
        require(history.timestamp()==in.timestamp,"CPU fallback timestamp");expected_timestamp=in.timestamp;
        sample(tick==14?"cpu-fallback":"cpu-continuation");
      }
      run(cpu.input(16,owner.generation(),21,13,true,false),"GPU-return");
      // A clear fallback needs no prior download; return with an empty GPU stack
      // isolates exactly one full-canvas seed upload from all source uploads.
      auto clear=cpu.input(17,owner.generation(),21,13,true,true,false,"XOR");
      const auto downloads=history.costs().download_bytes;
      require(!history.begin(clear),"clear fallback admitted");require(bool(history.cpu_base(clear)),"blank fallback base");
      require(history.costs().download_bytes==downloads,"clear fallback downloaded history");
      cpu.commit(clear);require(history.commit_cpu(cpu.frame(clear.timestamp)),"clear CPU commit");expected_timestamp=clear.timestamp;sample("clear-cpu-fallback");
      const auto uploads=history.costs().upload_bytes;
      run(cpu.input(18,owner.generation(),21,13,false,false),"empty-GPU-return");
      require(history.costs().upload_bytes-uploads==21*13*4,"CPU return seed cost");
      // Loss with a valid owned snapshot restores exactly, with no warning/reset.
      // Validation has already materialized the transfer. A retaining reader
      // must promote that lease without waiting on or mapping the GPU again.
      if(validation)owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation()).throw_read_for_test();});
      auto seed=history.capture(true);
      require(seed && (!validation || seed==previous_observation),"explicit recovery can retain the observed lease");
      const auto old_epoch=owner.generation();owner.lose();require(history.lost(old_epoch),"snapshot loss notification");
      require(warning_count==0 && history.retained_cpu()==seed && !history.capture(true,true),"valid recovery seed survives loss without a stale GPU view");
      observed=owner.start(Mode::vulkan);require(owner.state()==DeviceState::ready,"device retry");
      run(cpu.input(19,owner.generation(),21,13,true,false),"snapshot-restored");
      require(!history.lost(old_epoch) && history.costs().resets==0,"stale epoch reset replacement");
      auto stale=cpu.input(20,old_epoch,21,13,true,false);
      require(!history.begin(stale),"stale source epoch admitted");sample("stale-epoch-rejected");
      // A second loss has no current CPU snapshot: warn once, preserve the reset
      // through an aborted recovery frame, consume it only on successful commit.
      const auto lost_epoch=owner.generation();owner.lose();require(history.lost(lost_epoch),"unsnapshotted loss");
      require(!history.retained_cpu() && !history.capture(true,true),"observation-only history must reset after loss");
      require(!history.lost(lost_epoch) && warning_count==1,"duplicate loss warning");
      observed=owner.start(Mode::vulkan);require(owner.state()==DeviceState::ready,"second retry");
      auto aborted=cpu.input(21,owner.generation(),21,13,true,false);
      require(history.begin(aborted) && history.abort() && history.costs().resets==0 && warning_count==1,"aborted reset consumed");
      run(cpu.input(22,owner.generation(),21,13,true,false),"one-time-reset",true);
      run(cpu.input(23,owner.generation(),21,13,true,false),"after-reset-no-clear");
      require(history.costs().resets==1 && warning_count==1,"reset repeated");
      // A completed prior target remains pinned until the consuming frame fence
      // is published complete, even after its original consumer is released.
      owner.operate(owner.generation(),[&](auto*){auto &pool=owner.resources(owner.generation());require(pool.drain(),"held setup");pool.poll();pool.hold_completions(true);});
      auto held=cpu.input(24,owner.generation(),21,13,true,false);
      require(history.begin(held) && history.submit(),"held history submission");cpu.commit(held);expected_timestamp=held.timestamp;
      auto next=cpu.input(25,owner.generation(),21,13,true,false);
      owner.operate(owner.generation(),[&](auto*){auto &pool=owner.resources(owner.generation());require(pool.drain(),"held real fences");
        require(pool.stats().inflight==2,"parent target retired before consuming fence");});
      require(!history.begin(next) && std::string(history.reason())=="queue-full","held dependency slot recycled");
      owner.operate(owner.generation(),[&](auto*){auto &pool=owner.resources(owner.generation());pool.hold_completions(false);pool.poll();});
      sample("held-dependency-release");run(next,"next-after-held-fence");
      // Existing submit-failure injection is loss, unlike recoverable cancellation.
      require(bool(history.capture(true)),"snapshot before null-fence path");
      auto failed=cpu.input(26,owner.generation(),21,13,true,false);
      owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation()).fail_submit_for_test();});
      require(history.begin(failed) && !history.submit() && owner.state()==DeviceState::failed,"submit failure did not lose owner");
      require(warning_count==1,"valid snapshot submit loss warned");
      observed=owner.start(Mode::vulkan);require(owner.state()==DeviceState::ready,"submit-loss retry");
      run(cpu.input(27,owner.generation(),21,13,true,false),"next-after-submit-loss");
    }
    cpu_stream.close();gpu_stream.close();require(bool(cpu_stream) && bool(gpu_stream),"packed stream write");
    const auto costs=history.costs();
    CanvasInput huge;huge.width=huge.height=1u<<31;
    require(!history.cpu_base(huge) && !history.begin(huge),"overflow CPU base extent");
    history.close();owner.operate(owner.generation(),[&](auto*){require(owner.resources(owner.generation()).drain(),"history teardown drain");owner.resources(owner.generation()).poll();});
    unsigned controls=1;
    bool worker_rejected=false;
    std::thread worker([&] {try{history.cpu_base(CanvasInput{});}catch(const std::logic_error&){worker_rejected=true;}});
    worker.join();require(worker_rejected,"worker changed history state");++controls;
    {
      CanvasInput one;one.width=one.height=1;one.timestamp=std::chrono::nanoseconds(42);
      auto old=std::make_unique<HistoryCanvas>(owner,2,[](auto*){});
      require(old->begin(one) && old->submit(),"close setup");old->close();settle();
      HistoryCanvas replacement(owner,2,[](auto*){});
      require(replacement.begin(one),"output ID reuse");old->close();old.reset();
      require(replacement.submit(),"old close detached replacement");replacement.close();settle();++controls;
      old=std::make_unique<HistoryCanvas>(owner,2,[](auto*){});
      require(old->begin(one) && old->submit(),"old epoch close setup");
      owner.lose();observed=owner.start(Mode::vulkan);require(owner.state()==DeviceState::ready,"close retry");
      HistoryCanvas fresh(owner,2,[](auto*){});
      require(fresh.begin(one),"fresh output ID");old->close();old.reset();
      require(fresh.submit(),"stale close detached fresh epoch");fresh.close();settle();++controls;
      HistoryCanvas dispatch(owner,3,[](auto*){});
      require(dispatch.begin(one) && dispatch.submit() && dispatch.begin(one),"dispatch setup");
      DeviceOwner::cancel_dispatch_for_test(true);
      require(!dispatch.submit() && !dispatch.abort() && dispatch.revision()==1,"dispatch failure lost reservation");
      dispatch.close();DeviceOwner::cancel_dispatch_for_test(false);
      require(dispatch.submit() && dispatch.revision()==2,"dispatch retry replayed/lost frame");dispatch.close();++controls;
      owner.operate(owner.generation(),[&](auto*) {auto &pool=owner.resources(owner.generation());require(pool.drain(),"dispatch cleanup");pool.poll();
        require(pool.stats().inflight==0,"dispatch leaked reservation or parent pin");});++controls;
      unsigned missing_warnings=0;
      HistoryCanvas reordered(owner,5,[&](auto*){++missing_warnings;});
      require(reordered.begin(one) && reordered.submit(),"reordered loss setup");settle();
      const auto a=owner.generation();owner.lose();observed=owner.start(Mode::vulkan);
      require(owner.state()==DeviceState::ready,"reordered retry B");
      owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation());});
      auto clear=one;clear.clear=true;auto resize=one;resize.width=2;
      require(!reordered.begin(clear) && !reordered.begin(resize) && owner.resource_stats().inflight==0,
        "clear/resize reserved before stale loss delivery");
      require(reordered.lost(a) && missing_warnings==1,"delayed loss warning");
      require(reordered.begin(clear),"recovery reservation B");
      const auto b=owner.generation();owner.lose();require(reordered.lost(b) && missing_warnings==1,"duplicate warning for missing content");
      require(owner.resource_stats().inflight==0,"lost replacement reservation leaked");
      observed=owner.start(Mode::vulkan);require(owner.state()==DeviceState::ready,"reordered retry C");
      require(reordered.begin(clear) && reordered.submit() && reordered.costs().resets==1 && missing_warnings==1,
        "reordered recovery duplicated reset");settle();
      require(!reordered.lost(a) && !reordered.lost(b),"late loss invalidated recovered canvas");
      reordered.close();settle();require(owner.resource_stats().inflight==0,"reordered loss leaked slot");++controls;
    }
    Json pressure_result,sdl_pressure;
    for(const unsigned limit:{16u,12u}) {
      DeviceOwner pressure_owner;auto pressure=pressure_owner.start(Mode::vulkan);require(pressure_owner.state()==DeviceState::ready,"pressure owner");
      pressure_owner.operate(pressure.generation,[&](auto*){pressure_owner.resources(pressure.generation,limit);});
      HistoryCanvas canvas(pressure_owner,1,[](auto*){});
      // SRCALPHA has reclaimable scratch. SDL fills its entire budget with
      // just the source, upload and committed target.
      freej_engine::FrameStore source;const std::uint32_t pixel=0xff770044;
      source.publish(source.prepare(&pixel,{1,1,4,freej_engine::FrameFormat::rgba32}));auto frame=source.acquire();
      FrozenDraw draw;draw.frame=frame;draw.image={frame->source_incarnation,pressure.generation,frame->generation,frame->layout};
      draw.geometry.init(1,1,32);draw.blit_type=Blit::SDL;draw.blit_name=limit==12?"SDL":"SRCALPHA";
      CanvasInput one;one.width=one.height=1;one.draws={draw};one.timestamp=std::chrono::nanoseconds(73);
      require(canvas.begin(one) && canvas.submit() && pressure_owner.resource_stats().bytes==limit,"tight GPU history setup");
      require(pressure_owner.resource_stats().downloads==0,"display-only pressure queued a download");
      auto expected=frame;
      for(int tick=1;tick<=(limit==12?3:1);++tick) {
        require(!canvas.begin(one) && std::string(canvas.reason())=="byte-budget","missing no-clear pressure");
        auto recovered=canvas.cpu_base(one);
        require(recovered && recovered->pixels==expected->pixels && recovered->timestamp==one.timestamp,
          limit==12?"tight SDL dependent CPU readback":"tight SRCALPHA dependent CPU readback");
        require(canvas.cpu_base(one)==recovered && canvas.costs().download_bytes==4,"tight repeated download");
        if(limit==12) {
          // Live fallback commits a CPU result and uploads it for presentation.
          // Later ticks must use that exact revision without another download.
          one.timestamp+=std::chrono::nanoseconds(1);
          const std::uint32_t next=pixel+tick;
          auto cpu_result=source.prepare(&next,frame->layout);
          source.publish(cpu_result);cpu_result->timestamp=one.timestamp;expected=source.acquire();
          require(canvas.commit_cpu(expected,false),"tight CPU history commit");
          auto seed=one;seed.draws.clear();seed.presentation_seed=true;
          require(canvas.begin(seed) && canvas.submit(),"tight CPU history presentation");
          require(pressure_owner.operate(pressure.generation,[&](auto*) {
            require(pressure_owner.resources(pressure.generation).drain(),"tight presentation settle");
          }),"tight presentation owner");
        }
      }
      require(canvas.costs().warnings==0 && canvas.costs().resets==0 && pressure_owner.state()==DeviceState::ready,"pressure treated as device loss");
      require(pressure_owner.resource_stats().peak_bytes<=limit,"readback exceeded tight budget");
      canvas.close();pressure_owner.retire();require(pressure_owner.resource_stats().bytes==0,"tight history leak");
      (limit==12?sdl_pressure:pressure_result)=Json::Object{{"limit",int(limit)},{"peakBytes",int(pressure_owner.resource_stats().peak_bytes)},
        {"downloadBytes",int(canvas.costs().download_bytes)},{"finalBytes",int(pressure_owner.resource_stats().bytes)}};++controls;
    }
    {
      DeviceOwner tiny;auto pressure=tiny.start(Mode::vulkan);require(tiny.state()==DeviceState::ready,"tiny history owner");
      tiny.operate(pressure.generation,[&](auto*){tiny.resources(pressure.generation,16);});
      HistoryCanvas canvas(tiny,1,[](auto*){});
      CanvasInput empty;empty.width=3;empty.height=1;
      require(!canvas.begin(empty) && std::string(canvas.reason())=="byte-budget" && tiny.resource_stats().allocations==0,
        "unrecoverable history admitted");
      empty.width=2;
      require(canvas.begin(empty) && canvas.submit() && canvas.begin(empty) && canvas.submit(),"full history ring setup");
      auto recovered=canvas.cpu_base(empty);
      require(recovered && recovered->pixels==std::vector<std::uint32_t>(2),"idle history slot blocked download");
      require(tiny.resource_stats().peak_bytes==16 && tiny.resource_stats().downloads==1,"history ring budget");
      canvas.close();tiny.retire();require(tiny.resource_stats().bytes==0,"history ring leak");++controls;
    }
    {
      // A late sibling cannot spend the space needed by a retained canvas.
      // Repeat in reverse order with the smaller output's fence held.
      DeviceOwner shared;auto state=shared.start(Mode::vulkan);require(shared.state()==DeviceState::ready,"shared history owner");
      shared.operate(state.generation,[&](auto*){shared.resources(state.generation,32);});
      HistoryCanvas first(shared,1,[](auto*){}),second(shared,2,[](auto*){});
      CanvasInput wide;wide.width=4;wide.height=1;
      CanvasInput small;small.width=small.height=1;
      require(first.begin(wide) && first.submit(),"first shared history");
      require(!second.begin(small) && std::string(second.reason())=="byte-budget","late sibling consumed reserved readback");
      require(first.cpu_base(wide) && shared.resource_stats().downloads==1,"first history stranded");
      first.close();
      freej_engine::FrameStore colors;
      auto picture=[&](std::uint32_t color){
        colors.publish(colors.prepare(&color,{1,1,4,freej_engine::FrameFormat::rgba32}));
        auto in=small;in.picture=colors.acquire();return in;
      };
      auto red=picture(0xffff0000),green=picture(0xff00ff00);
      shared.operate(state.generation,[&](auto*){shared.resources(state.generation).hold_output_for_test(2,true);});
      require(second.begin(red) && second.submit(),"second shared history");
      HistoryCanvas third(shared,3,[](auto*){});
      require(!third.begin(wide) && std::string(third.reason())=="byte-budget","larger sibling consumed reserved readback");
      require(third.begin(green) && third.submit(),"independent small canvas denied");
      require(shared.resource_stats().downloads==1,"shared display queued a download");
      auto front=third.cpu_base(green);
      require(front && front->pixels==green.picture->pixels,"independent small readback blocked");
      shared.operate(state.generation,[&](auto*){shared.resources(state.generation).hold_output_for_test(2,false);});
      auto behind=second.cpu_base(red);
      require(behind && behind->pixels==red.picture->pixels && shared.resource_stats().downloads==3 && shared.resource_stats().peak_bytes==32,
        "shared history download budget");
      second.close();third.close();shared.retire();require(shared.resource_stats().bytes==0,"shared history leak");++controls;
    }
    for(bool alpha_first:{true,false}) {
      // Only the blank canvas needs a reservation. The alpha canvas owns
      // scratch and must trade it even when its download appears to fit.
      DeviceOwner shared;auto state=shared.start(Mode::vulkan);
      require(shared.state()==DeviceState::ready,"mixed history owner");
      shared.operate(state.generation,[&](auto*){shared.resources(state.generation,24);});
      HistoryCanvas alpha(shared,1,[](auto*){}),blank(shared,2,[](auto*){});
      freej_engine::FrameStore source;const std::uint32_t pixel=0xff770044;
      source.publish(source.prepare(&pixel,{1,1,4,freej_engine::FrameFormat::rgba32}));
      auto frame=source.acquire();
      FrozenDraw draw;draw.frame=frame;draw.image={frame->source_incarnation,state.generation,frame->generation,frame->layout};
      draw.geometry.init(1,1,32);draw.blit_type=Blit::SDL;draw.blit_name="SRCALPHA";
      CanvasInput empty;empty.width=empty.height=1;
      auto color=empty;color.draws={draw};
      require(alpha.begin(color) && alpha.submit() && blank.begin(empty) && blank.submit(),"mixed history admission");
      require(shared.resource_stats().bytes==20 && !shared.resource_stats().downloads,"mixed display budget");
      for(bool colored:{alpha_first,!alpha_first}) {
        auto read=colored?alpha.cpu_base(color):blank.cpu_base(empty);
        require(read && read->pixels==std::vector<std::uint32_t>{colored?pixel:0u},"mixed history sibling stranded");
      }
      require(shared.resource_stats().peak_bytes==24 && shared.resource_stats().downloads==2 &&
        !alpha.costs().warnings && !blank.costs().warnings,"mixed history pressure or loss");
      alpha.close();blank.close();shared.retire();require(shared.resource_stats().bytes==0,"mixed history leak");++controls;
    }
    std::ofstream out(output/"results.json");out<<Json(Json::Object{{"frames",frames},{"captured",int(captured)},
      {"productions",int(cpu.productions)},{"warnings",warnings},{"ordinaryDisplayDownloadBytes",std::int64_t(display_bytes)},
      {"gpuCommits",std::int64_t(costs.gpu_commits)},{"cpuCommits",std::int64_t(costs.cpu_commits)},
      {"aborts",std::int64_t(costs.aborts)},{"resets",std::int64_t(costs.resets)},
      {"uploadBytes",std::int64_t(costs.upload_bytes)},{"downloadBytes",std::int64_t(costs.download_bytes)},
      {"canvasCopyBytes",std::int64_t(costs.canvas_copy_bytes)},{"submitRecordNs",std::int64_t(costs.submit_record_ns)},
      {"downloadNs",std::int64_t(costs.download_ns)},{"controls",int(controls)},{"pressure",pressure_result},{"sdlPressure",sdl_pressure},
      {"mode",mode},{"device",device_info},{"elapsedNs",std::int64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now()-started).count())}}).dump()<<'\n';require(bool(out),"results write");
    owner.retire();std::cout<<"history captured="<<captured<<" productions="<<cpu.productions<<" resets="<<costs.resets<<'\n';return 0;
  }catch(const std::exception &error){std::cerr<<error.what()<<" ("<<SDL_GetError()<<")\n";return 1;}
}
