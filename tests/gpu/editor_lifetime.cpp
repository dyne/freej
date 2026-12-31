#include "editor/sequence_preview.h"
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <future>
#include <iostream>
#ifdef FREEJ_EDITOR_GPU
#include "gpu/editor_preview.h"
#endif
using namespace freej_edit;
using namespace freej_engine;
void require(bool ok,const char *why){if(!ok)throw std::runtime_error(why);}
template<class Work> void failure(CompositionError expected,Work work) {
  bool caught=false;try{work();}catch(const CompositionFailure &e){caught=e.code==expected;}require(caught,"wrong or absent composition failure");
}
CompositionOptions options(const Project &p,std::size_t retained=2) {
  CompositionOptions result;result.workers=2;result.retained_ticks=retained;
  result.request_at=[&p](auto n,const auto &r){auto next=p.request(n,r.epoch);next.revision=r.revision;return next;};return result;
}
struct Gate {
  std::mutex mutex;std::condition_variable changed;bool entered=false,released=false;
  void hold(const Preparation &control) {
    std::stop_callback stopped(control.stop,[&]{changed.notify_all();});std::unique_lock lock(mutex);
    entered=true;changed.notify_all();
    const bool settled=changed.wait_for(lock,std::chrono::seconds(5),[&]{return released || control.cancelled();});
    lock.unlock();require(settled,"barrier cleanup deadline");control.checkpoint();
  }
  bool await(){std::unique_lock lock(mutex);return changed.wait_for(lock,std::chrono::seconds(5),[&]{return entered;});}
  void release(){std::lock_guard lock(mutex);released=true;changed.notify_all();}
};
std::unique_ptr<CompositionClock> instrumented(const Project &p,std::shared_ptr<SequencePreviewSource> source,CompositionOptions settings,Gate *gate=nullptr) {
  settings.prepare_picture=[source,gate](std::size_t,const auto &r,const auto &,const auto &control) {
    auto prepared=prepare_sequence_picture(*source,r,control);if(gate)gate->hold(control);return prepared;
  };
  const auto &v=p.layout();return std::make_unique<CompositionClock>(std::vector<std::shared_ptr<CompositionSource>>{source},
      std::vector<CompositionView>{{unsigned(v.width),unsigned(v.height),{0}}},std::move(settings));
}
std::shared_ptr<SequencePreviewSource> sequence(const Project &p) {
  return std::dynamic_pointer_cast<SequencePreviewSource>(sequence_source(p,p.layout(),false,true,true));
}
void cpu_controls(const Project &p) {
  auto r=p.request(0,7),next=p.request(1,7);
  for(int extracted=0;extracted<3;++extracted) {
    auto clock=sequence_preview_clock(p,p.layout(),options(p,1),true,true);auto held=clock->evaluate(r);
    require(held->views.empty() && held->prepared_views.size()==1 && !held->contributions[0].picture && held->contributions[0].deferred,"fake pixel lease");
    require(!held->prepared_views[0]->bind_admission,"published mutation callback remained callable");
    FrameLease image;std::shared_ptr<const void> payload;
    if(extracted==2)payload=held->prepared_views[0]->payload;
    else {
      const auto &data=*std::static_pointer_cast<const SequencePreview>(held->prepared_views[0]->payload);
      require(!data.draws.empty(),"retention fixture has no source");image=extracted?data.draws[0].coordinates:data.draws[0].source;
    }
    held.reset();failure(CompositionError::capacity,[&]{clock->evaluate(next);});
    image.reset();payload.reset();require(bool(clock->evaluate(next)),"extracted lease release did not recover admission");
  }
  {
    auto clock=sequence_preview_clock(p,p.layout(),options(p),true,false);auto gap=r;
    gap.frame=p.output_count()+1;gap.begin=p.finish+Rational(p.cadence.den,p.cadence.num);gap.end=gap.begin+Rational(p.cadence.den,p.cadence.num);gap.first_sample=gap.end_sample=0;
    auto held=clock->evaluate(gap);auto payload=held->prepared_views[0]->payload;
    require(std::static_pointer_cast<const SequencePreview>(payload)->draws.empty(),"gap retention fixture not empty");held.reset();
    auto second_request=r;second_request.epoch=8;auto second=clock->evaluate(second_request);
    auto third=next;third.epoch=8;failure(CompositionError::capacity,[&]{clock->evaluate(third);});
    payload.reset();require(bool(clock->evaluate(third)),"gap payload admission did not release");
  }
  for(bool watchdog:{false,true}) {
    auto source=sequence(p);Gate gate;auto settings=options(p);settings.stall_watchdog=watchdog;settings.timeout=std::chrono::milliseconds(watchdog?200:5000);
    auto clock=instrumented(p,source,settings,&gate);
    auto pending=std::async(std::launch::async,[&] {
      try{clock->evaluate(r);return -1;}catch(const CompositionFailure &e){return int(e.code);}
    });
    const bool entered=gate.await();if(!entered){gate.release();pending.wait();throw std::runtime_error("barrier never entered");}
    if(!watchdog){clock->cancel();gate.release();}
    const bool settled=pending.wait_for(std::chrono::seconds(3))==std::future_status::ready;
    gate.release();require(settled,"cancel/watchdog did not settle admitted worker");
    require(pending.get()==int(watchdog?CompositionError::deadline:CompositionError::cancelled),"cancel/watchdog classification");
    auto retry=clock->evaluate(next);require(retry->request==next && retry->prepared_views.size()==1,"retry published stale request");
    auto oracle=sequence_preview_clock(p,p.layout(),options(p),true,true,false)->evaluate(next);
    require(retry->audio.channels==oracle->audio.channels && retry->audio.samples==oracle->audio.samples,"cancel/watchdog changed audio interval");
  }
}
#ifdef FREEJ_EDITOR_GPU
SequencePreview budget_picture(unsigned width,unsigned height,std::uint64_t incarnation) {
  const auto frame=[](unsigned w,unsigned h,std::uint64_t id,std::uint32_t pixel) {
    auto storage=std::make_shared<Frame>();
    storage->layout={w,h,std::size_t(w)*4,FrameFormat::rgba32};
    storage->generation=1;
    storage->source_incarnation=id;
    storage->pixels.assign(std::size_t(w)*h,pixel);
    return storage;
  };
  SequencePreview preview;
  preview.width=width;
  preview.height=height;
  SequencePreviewDraw draw;
  draw.draw.alpha=Rational(1);
  draw.source=frame(width,height,incarnation,0xff123456);
  draw.coordinates=frame(std::max(width,height),2,incarnation+1,0xff0000ff);
  preview.draws.push_back(std::move(draw));
  return preview;
}

void budget_controls() {
  using namespace freej_gpu;
  constexpr std::uint64_t rgba=3840*2160*4, coordinates=3840*2*4;
  constexpr auto exact=5*rgba+2*coordinates;
  const auto uhd=budget_picture(3840,2160,1);
  {
    DeviceOwner owner(exact-1);
    owner.start(Mode::vulkan);
    require(owner.state()==DeviceState::ready,"one-byte-short budget fixture device");
    const auto refused=render_editor_preview(owner,1,uhd,true);
    require(!refused.token && std::string_view(refused.reason)=="byte-budget","one byte short allocated UHD");
    require(owner.resource_stats().allocations==0 && owner.resource_stats().bytes==0,"budget rejection touched driver allocations");
  }
  DeviceOwner owner(exact);
  const auto probe=owner.start(Mode::vulkan);
  require(owner.state()==DeviceState::ready,"exact budget fixture device");
  const auto epoch=probe.generation;
  const auto hd=budget_picture(1920,1080,3);
  struct ReleaseHold {
    DeviceOwner &owner;
    std::uint64_t epoch;
    ~ReleaseHold() {
      owner.operate(epoch,[&](auto*){
        auto &pool=owner.resources(epoch);
        pool.hold_completions(false);
        pool.hold_upload_completions_for_test(false);
      });
    }
  } cleanup{owner,epoch};
  // Leave two completed, compatible HD target slots cached before the seek.
  const auto warm=render_editor_preview(owner,1,hd,true);
  const auto warm_second=render_editor_preview(owner,1,hd,true);
  require(warm.token && warm_second.token,"warm two target slots");
  owner.operate(epoch,[&](auto*){
    auto &pool=owner.resources(epoch);
    require(pool.drain() && pool.release(warm.token) && pool.release(warm_second.token),"retire warm target slots");
  });
  owner.operate(epoch,[&](auto*){owner.resources(epoch).hold_completions(true);});
  const auto older=render_editor_preview(owner,1,hd,true);
  require(bool(older.token),older.reason);
  owner.operate(epoch,[&](auto*){
    auto &pool=owner.resources(epoch);
    require(pool.release(older.token) && pool.drain(),"release and signal HD budget fixture");
    pool.poll();
  });
  const auto held=owner.resource_stats();
  require(held.inflight==1 && held.held_signals>0,"old generation fixture was not held");
  const auto overlap=render_editor_preview(owner,1,uhd,true);
  require(!overlap.token && std::string_view(overlap.reason)=="byte-budget-pending","overlap omitted retained HD resources");
  const auto pressured=owner.resource_stats();
  require(pressured.allocations==held.allocations && pressured.bytes<held.bytes && pressured.inflight==1,
          "resize must evict idle resources without allocating or overwriting held resources");
  const auto deferred=render_editor_preview(owner,1,hd,true);
  require(!deferred.token && std::string_view(deferred.reason)=="byte-budget-pending",
          "pressure did not reduce admission to one slot");
  owner.operate(epoch,[&](auto*){
    auto &pool=owner.resources(epoch);
    pool.hold_completions(false);
    pool.poll();
  });
  const auto frame=render_editor_preview(owner,1,uhd,true);
  require(bool(frame.token),frame.reason);
  owner.operate(epoch,[&](auto*){
    auto &pool=owner.resources(epoch);
    require(pool.stats().bytes==exact && pool.stats().peak_bytes==exact,"admission and allocated UHD bytes diverged");
    require(pool.drain(),"UHD readback fence");
    std::vector<unsigned char> output;
    require(pool.read(frame.token,output) && output.size()==rgba,"native UHD readback extent");
    constexpr std::array<unsigned char,4> sample{0x12,0x34,0x56,0xff};
    require(std::equal(sample.begin(),sample.end(),output.begin()) &&
            std::equal(sample.begin(),sample.end(),output.end()-4),"UHD draw samples");
    require(pool.release(frame.token),"release UHD frame");
    require(pool.stats().inflight==0,"budget fixture left a frame in flight");
  });
  const auto settled=owner.resource_stats();
  for (int n=0;n<3;++n) {
    const auto reused=render_editor_preview(owner,1,uhd,true);
    require(bool(reused.token),reused.reason);
    owner.operate(epoch,[&](auto*){
      auto &pool=owner.resources(epoch);
      require(pool.drain() && pool.release(reused.token),"repeated UHD retirement");
      require(pool.stats().allocations==settled.allocations && pool.stats().bytes==exact &&
              pool.stats().inflight==0,"repeated UHD did not settle into the same allocation");
    });
  }
  owner.operate(epoch,[&](auto*){
    auto &pool=owner.resources(epoch);
    pool.hold_upload_completions_for_test(true);
    pool.fail_allocation_after(1);
  });
  const auto allocation=render_editor_preview(owner,1,hd,true);
  require(!allocation.token && std::string_view(allocation.reason)=="download-allocation","resize allocation fault not exercised");
  const auto failed=owner.resource_stats();
  require(failed.inflight==0 && failed.bytes<exact,"partial allocation retained a slot");
  require(failed.fences==failed.fence_releases+2,"failed frame must leave two submitted uploads pending");
  owner.operate(epoch,[&](auto*){owner.resources(epoch).fail_allocation_after(-1);});

  const auto pending=render_editor_preview(owner,1,uhd,true);
  require(!pending.token && std::string_view(pending.reason)=="byte-budget","pending uploads must retain their memory charge");
  const auto held_uploads=owner.resource_stats();
  constexpr std::uint64_t hd_upload_bytes=2*(1920*1080*4+1920*2*4);
  require(held_uploads.inflight==0 && held_uploads.allocations==failed.allocations &&
          held_uploads.fence_releases==failed.fence_releases && held_uploads.bytes>=hd_upload_bytes,
          "rejection reallocated or released a pending upload");
  owner.operate(epoch,[&](auto*){
    auto &pool=owner.resources(epoch);
    pool.hold_upload_completions_for_test(false);
    // This offline test waits for submitted uploads before trying exact-budget
    // recovery. Interactive rendering still observes completion through poll().
    require(pool.drain(),"settle uploads after the failed frame");
    require(pool.stats().fences==pool.stats().fence_releases,"orphan upload fences were not retired");
  });
  const auto recovered=render_editor_preview(owner,1,uhd,true);
  require(bool(recovered.token),recovered.reason);
  require(owner.resource_stats().bytes==exact && owner.resource_stats().peak_bytes==exact,
          "UHD recovery retained incompatible uploads or exceeded the budget");
  owner.lose();
  const auto lost=owner.resource_stats();
  require(lost.bytes==0 && lost.inflight==0 && lost.allocations==lost.releases,"lost device retained payload charges");
  const auto resumed=owner.start(Mode::vulkan);
  require(owner.state()==DeviceState::ready && resumed.generation!=epoch,"budget fixture did not replace lost device");
  const auto restarted=render_editor_preview(owner,1,uhd,true);
  require(bool(restarted.token),restarted.reason);
  owner.operate(resumed.generation,[&](auto*){
    auto &pool=owner.resources(resumed.generation);
    std::vector<unsigned char> bytes;
    require(!pool.read(recovered.token,bytes) && !pool.release(recovered.token),"new device reused a stale token");
    require(pool.drain() && pool.release(restarted.token),"restarted UHD fence");
  });
  require(owner.retire() && owner.resource_stats().bytes==0,"retired pool retained bytes");
}

void gpu_controls(const Project &p,freej_gpu::DeviceOwner &owner) {
  using namespace freej_gpu;
  auto r=p.request(0,11),b=p.request(1,11),c=p.request(2,11);
  {
    auto source=sequence(p);auto clock=instrumented(p,source,options(p));EditorPreviewSession session(owner,70);
    struct ReleaseHold {DeviceOwner &owner;~ReleaseHold(){owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation()).hold_completions(false);owner.resources(owner.generation()).poll();});}} cleanup{owner};
    owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation()).hold_completions(true);});
    session.expect(r);auto a=clock->evaluate(r);std::weak_ptr<const CompositionRequest> admission=a->identity;auto first=session.submit(a);require(bool(first.token),session.reason());session.release(first);a.reset();
    session.expect(b);auto second_result=clock->evaluate(b);auto second=session.submit(second_result);require(bool(second.token),session.reason());session.release(second);second_result.reset();
    const auto prepared=source->preview_stats().preparations;
    failure(CompositionError::capacity,[&]{clock->evaluate(c);});require(source->preview_stats().preparations==prepared,"queue pressure prepared another source");
    owner.operate(owner.generation(),[&](auto*){auto &pool=owner.resources(owner.generation());require(pool.drain(),"held real fence wait");pool.poll();require(pool.stats().inflight==2 && pool.stats().held_signals>0,"held completion fixture was vacuous");});
    require(!admission.expired(),"GPU fence lost clock admission");auto cached=clock->evaluate(b);const auto submitted=owner.resource_stats().submitted;
    auto stopped=std::async(std::launch::async,[&]{session.stop();});require(stopped.wait_for(std::chrono::seconds(1))==std::future_status::ready,"stop waited on a fence");stopped.get();
    require(!session.submit(cached).token && owner.resource_stats().submitted==submitted,"stopped output submitted");cached.reset();
    owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation()).hold_completions(false);});
    failure(CompositionError::capacity,[&]{clock->evaluate(c);});require(session.poll(),"owner completion poll rejected");
    require(admission.expired(),"retired fence retained old admission");require(bool(clock->evaluate(c)),"completion release did not restore clock capacity");
  }
  {
    auto clock=sequence_preview_clock(p,p.layout(),options(p),true,true);EditorPreviewSession session(owner,71);
    session.expect(r);auto old=clock->evaluate(r);auto output=session.submit(old,true);require(bool(output.token),session.reason());
    owner.operate(owner.generation(),[&](auto*){require(owner.resources(owner.generation()).drain(),"stale fixture wait");});
    std::vector<unsigned char> original;require(session.observe(output,original),"initial observe");
    auto changed=b;changed.epoch=12;session.expect(changed);auto newer=clock->evaluate(changed);
    std::vector<unsigned char> rejected;require(!session.observe(output,rejected) && !session.submit(old).token,"stale seek published");
    newer.reset();auto back=r;back.epoch=13;session.expect(back);auto returned=clock->evaluate(back);auto fresh=session.submit(returned,true);require(bool(fresh.token),session.reason());
    require(!session.current(output) && !session.submit(old).token,"A-B-A resurrected old admission");
    owner.operate(owner.generation(),[&](auto*){require(owner.resources(owner.generation()).drain(),"new output wait");});
    std::vector<unsigned char> current;require(session.observe(fresh,current) && current==original,"new epoch changed delivery bytes");
    auto reload=back;++reload.revision;session.expect(reload);require(!session.observe(fresh,current) && !session.submit(returned).token,"stale reload published");
    session.release(output);session.release(fresh);old.reset();returned.reset();
  }
  {
    auto source=sequence(p);auto clock=instrumented(p,source,options(p));EditorPreviewSession session(owner,72);session.expect(r);auto prepared=clock->evaluate(r);
    const auto count=source->preview_stats().preparations;
    owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation()).abort_submissions_for_test(1);});
    require(!session.submit(prepared,true).token && std::strcmp(session.reason(),"editor-submit")==0,"submit failure control");
    auto output=session.submit(prepared,true);require(bool(output.token) && source->preview_stats().preparations==count,"retry reran source");
    const auto epoch=owner.generation();owner.lose();require(!session.current(output),"lost epoch remained consumable");require(owner.retire(),"retire lost device");
    auto retried=owner.start(Mode::vulkan);require(owner.state()==DeviceState::ready && retried.generation!=epoch,"new epoch retry");
    const auto before=owner.resource_stats();require(!session.submit(prepared,true).token,"old session accepted new device");const auto after=owner.resource_stats();
    require(before.submitted==after.submitted && before.bytes==after.bytes && before.allocations==after.allocations,"old session mutated replacement device");
    EditorPreviewSession retry(owner,73);retry.expect(r);auto fresh=retry.submit(prepared,true);require(bool(fresh.token) && fresh.token.epoch!=output.token.epoch,"retry reused old token");
    owner.operate(owner.generation(),[&](auto*){require(owner.resources(owner.generation()).drain(),"retry wait");});
    std::vector<unsigned char> bytes;require(retry.observe(fresh,bytes) && source->preview_stats().preparations==count,"retry did not consume retained data");retry.release(fresh);session.release(output);
    auto oracle=sequence_preview_clock(p,p.layout(),options(p),true,true,false)->evaluate(r);std::vector<unsigned char> expected;
    for(auto word:oracle->views[0]->pixels)for(int shift:{16,8,0,24})expected.push_back(word>>shift);
    require(bytes==expected,"device retry changed delivery pixels");
  }
}
#endif
int main(int argc,char **argv) {
  if(argc!=4)return 2;
  try {
    auto p=load_project(argv[1]);const std::filesystem::path destination(argv[2]);std::filesystem::create_directories(destination);
    const std::string mode=argv[3];const bool controls=mode=="controls";
    bool gpu=false;Json device;
#ifdef FREEJ_EDITOR_GPU
    freej_gpu::DeviceOwner owner;
    gpu=mode!="cpu" && std::strcmp(sequence_preview_reason(p,p.layout()),"none")==0;
    if(gpu) {
      const auto observed=owner.start(freej_gpu::Mode::vulkan);if(owner.state()!=freej_gpu::DeviceState::ready)return observed.state==freej_gpu::ProbeState::no_device || observed.state==freej_gpu::ProbeState::missing_loader?77:1;
      owner.operate(owner.generation(),[&](auto *d){auto props=SDL_GetGPUDeviceProperties(d);device=Json::Object{{"driver",SDL_GetGPUDeviceDriver(d)},{"device",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_NAME_STRING,"unknown")}};});
    }
    freej_gpu::EditorPreviewSession session(owner,1);
#endif
    auto clock=sequence_preview_clock(p,p.layout(),options(p),true,true,gpu);
    Json::Array frames;std::ofstream pcm(destination/"audio.f32",std::ios::binary);
    for(std::int64_t n=0;n<p.output_count();++n) {
      auto r=p.request(n,1);auto completed=clock->evaluate(r);std::vector<unsigned char> bytes;
#ifdef FREEJ_EDITOR_GPU
      session.expect(r);auto output=session.submit(completed,true);require(session.current(output),session.reason());
      if(output.token)owner.operate(owner.generation(),[&](auto*){require(owner.resources(owner.generation()).drain(),"normal wait");});
      require(session.observe(output,bytes),"normal consume");session.release(output);
#else
      require(completed->prepared_views.empty() && completed->views.size()==1,"CPU result lost pixels");
      for(auto word:completed->views[0]->pixels)for(int shift:{16,8,0,24})bytes.push_back(word>>shift);
#endif
      const auto name="frame-"+std::to_string(n)+".rgba";std::ofstream out(destination/name,std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());require(bool(out),"frame capture");
      pcm.write(reinterpret_cast<const char*>(completed->audio.samples.data()),completed->audio.samples.size()*sizeof(float));
      frames.emplace_back(Json::Object{{"frame",n},{"begin",r.begin.json()},{"end",r.end.json()},{"revision",std::int64_t(r.revision)},{"epoch",std::int64_t(r.epoch)},
        {"first_sample",r.first_sample},{"end_sample",r.end_sample},{"channels",completed->audio.channels},{"samples",std::int64_t(completed->audio.samples.size())}});
    }
    clock.reset();
    if(controls) {
      cpu_controls(p);
#ifdef FREEJ_EDITOR_GPU
      if(gpu){gpu_controls(p,owner);budget_controls();}
#endif
    }
    Json::Array barriers;
    if(controls)for(const auto *name:{"source-lease","coordinate-lease","payload-lease","gap-payload","cancelled-seek","watchdog-retry"})barriers.emplace_back(name);
#ifdef FREEJ_EDITOR_GPU
    if(controls && gpu)for(const auto *name:{"real-held-fences","bounded-source-work","stop-without-fence-wait","fence-admission-release","stale-seek","epoch-A-B-A","stale-reload","failed-submit-retry","device-epoch-retry","uhd-byte-budget","uhd-upload-fence-lag"})barriers.emplace_back(name);
#endif
    Json report=Json::Object{{"gpu",gpu},{"device",device},{"frames",std::move(frames)},{"controls",controls},{"barriers",std::move(barriers)},{"width",p.layout().width},{"height",p.layout().height}};
    std::ofstream(destination/"report.json")<<report.dump()<<'\n';std::cout<<"PASS preview lifetime frames="<<p.output_count()<<" gpu="<<gpu<<" controls="<<controls<<'\n';
  }catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
}
