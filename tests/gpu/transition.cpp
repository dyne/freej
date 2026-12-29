#include "gpu/transition.h"
#include "replay_fixture.h"
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <frei0r_freej.h>
#include <filter_instance.h>
#include <thread>
#ifdef FREEJ_FREI0R_BUNDLED
#include <context.h>
#include <frei0r/bundle.h>
extern "C" const f0r_plugin_descriptor_t freej_transition_fixture;
struct PluggerTestAccess {
  static bool bind(Context &context){return context.plugger.register_builtin(&context,&freej_transition_fixture);}
};
#endif
#ifdef FREEJ_TRANSITION_GPU
#include "gpu/transition_gpu.h"
#endif
using namespace freej_gpu;
using freej_gpu_test::require;
using freej_edit::Json;
freej_engine::FrameLease image(int w,int h,int id) {
  freej_engine::FrameStore store;std::vector<std::uint32_t> pixels(w*h);
  for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
    auto byte=[&](int c){return unsigned((x*37+y*71+id*59+c*43)&255);};
    pixels[y*w+x]=byte(0)|(byte(1)<<8)|(byte(2)<<16)|((x%4==0?0:byte(3))<<24);
    if(id==2) {
      if(x%5<3) {unsigned v=x%5==0?128:x%5==1?127:129;pixels[y*w+x]=(v*0x010101u);}
      else pixels[y*w+x]&=0xffffff;
    }
  }
  store.publish(store.prepare(pixels.data(),{unsigned(w),unsigned(h),std::size_t(w*4),freej_engine::FrameFormat::rgba32}));return store.acquire();
}
int main(int argc,char **argv) {
  if(argc!=4)return 2;
  try {
    std::filesystem::path out(argv[1]);std::filesystem::create_directories(out);std::string control=argv[2];
    Json::Array cases,rejected;std::ofstream frames(out/"frames.rgba",std::ios::binary);unsigned count=0;Json device,cache;
#ifdef FREEJ_TRANSITION_GPU
    DeviceOwner owner;auto observed=owner.start(Mode::vulkan);
    if(owner.state()!=DeviceState::ready)return observed.state==ProbeState::no_device || observed.state==ProbeState::missing_loader?77:1;
    owner.operate(observed.generation,[&](auto *gpu){auto props=SDL_GetGPUDeviceProperties(gpu);
      device=Json::Object{{"driver",SDL_GetGPUDeviceDriver(gpu)},{"device",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_NAME_STRING,"unknown")}};});
#endif
    for(int w:{1,17,31})for(bool reverse:{false,true})
    for(auto kind:{Transition::crossfade,Transition::wipe_left,Transition::wipe_right,Transition::wipe_up,Transition::wipe_down,Transition::luma_matte})
    for(std::int64_t tick:{-1,0,1,7,8,9,15,16,17,8,8,0}) {
      TransitionInput input;input.kind=kind;input.first=image(w,7,reverse?1:0);input.second=image(w,7,reverse?0:1);
      if(kind==Transition::luma_matte)input.matte=image(w,7,2);
      input.start=std::chrono::nanoseconds(101);input.duration=std::chrono::nanoseconds(16);input.clock=std::chrono::nanoseconds(101+tick);
      auto plan=plan_transition(input);require(bool(plan),plan.reason);
      require(plan.progress==unsigned(std::clamp<std::int64_t>(tick,0,16)*4096),"exact supplied clock");
      if(control=="clock")input.clock=std::chrono::nanoseconds(109);
      if(control=="order")std::swap(input.first,input.second);
      if(control=="direction" && kind==Transition::wipe_left)input.kind=Transition::wipe_right;
      if(control=="matte" && kind==Transition::luma_matte)input.matte=image(w,7,0);
      auto chosen=plan_transition(input);std::vector<unsigned char> bytes;
#ifdef FREEJ_TRANSITION_GPU
      auto admission=render_transition(owner,1,input,true);require(bool(admission.token),admission.reason);
      owner.operate(observed.generation,[&](auto*){auto &pool=owner.resources(observed.generation);
        require(pool.drain() && pool.read(admission.token,bytes) && pool.release(admission.token),"transition readback");pool.detach(1);});
#else
      for(auto word:transition_scalar(chosen))for(int shift:{16,8,0,24})bytes.push_back(word>>shift);
#endif
      // Endpoint bytes are checked independently of either kernel's math.
      if(control=="normal" && (tick<=0 || tick>=16)) {
        std::vector<unsigned char> endpoint;auto source=tick<=0?input.first:input.second;
        for(auto word:source->pixels)for(int shift:{16,8,0,24})endpoint.push_back(word>>shift);
        require(bytes==endpoint,"endpoint/hidden-RGB mismatch");
      }
      auto offset=frames.tellp();frames.write(reinterpret_cast<char*>(bytes.data()),bytes.size());
      cases.emplace_back(Json::Object{{"kind",int(kind)},{"width",w},{"height",7},{"reverse",reverse},{"tick",int(tick)},
        {"progress",int(plan.progress)},{"offset",int(offset)},{"bytes",int(bytes.size())}});++count;
    }
    TransitionInput valid;valid.first=image(17,7,0);valid.second=image(17,7,1);
    const auto reject=[&](TransitionInput input,const char *reason) {
      const auto plan=plan_transition(input);require(!plan && std::string(plan.reason)==reason,"invalid admission reason");
      require(transition_scalar(plan).empty(),"invalid scalar allocated output");
#ifdef FREEJ_TRANSITION_GPU
      auto before=owner.resource_stats();auto admitted=render_transition(owner,3,input,true);auto after=owner.resource_stats();
      require(!admitted.token && std::string(admitted.reason)==reason && before.bytes==after.bytes && before.allocations==after.allocations && before.submitted==after.submitted,"invalid request allocated/submitted");
#endif
      rejected.emplace_back(reason);
    };
    auto bad=valid;bad.first={};reject(bad,"transition-first");bad=valid;bad.second=image(18,7,1);reject(bad,"transition-extents");
    bad=valid;bad.kind=Transition::luma_matte;reject(bad,"transition-matte");bad.matte=image(17,8,2);reject(bad,"transition-extents");
    bad=valid;bad.kind=static_cast<Transition>(99);reject(bad,"transition-kind");bad=valid;bad.duration=std::chrono::nanoseconds(0);reject(bad,"transition-clock");
    bad=valid;bad.clock=std::chrono::nanoseconds(-1);reject(bad,"transition-clock");
    bad=valid;bad.plugin="directory:transition-fixture.so";reject(bad,"unsupported-mixer-plugin");
    bad=valid;bad.matte=image(17,7,2);reject(bad,"transition-arity");
    bad=valid;bad.second={};reject(bad,"transition-second");
    auto malformed=std::make_shared<freej_engine::Frame>(*valid.first);malformed->layout.stride_bytes+=4;
    bad=valid;bad.first=malformed;reject(bad,"transition-first");
    malformed=std::make_shared<freej_engine::Frame>(*valid.second);malformed->layout.format=freej_engine::FrameFormat::bgra32;
    bad=valid;bad.second=malformed;reject(bad,"transition-second");
    bad=valid;bad.start=std::chrono::nanoseconds(-1);reject(bad,"transition-clock");
    bad=valid;bad.duration=std::chrono::nanoseconds(-1);reject(bad,"transition-clock");
    auto longClock=valid;longClock.duration=std::chrono::nanoseconds(INT64_MAX);longClock.clock=std::chrono::nanoseconds(INT64_MAX/2);
    require(plan_transition(longClock).progress==32767,"overflow-free clock floor");
    longClock.start=std::chrono::nanoseconds(INT64_MAX-8);longClock.clock=std::chrono::nanoseconds(INT64_MAX-4);longClock.duration=std::chrono::nanoseconds(16);
    require(plan_transition(longClock).progress==16384,"overflow-free clock origin");
    longClock.clock=std::chrono::nanoseconds(0);require(plan_transition(longClock).progress==0,"before-start clock clamp");
    // Load and execute a real two-input frei0r module through the CPU host.
    {
      std::shared_ptr<Freior> plugin;
#ifdef FREEJ_FREI0R_BUNDLED
      Context context;require(PluggerTestAccess::bind(context),"register builtin mixer fixture");
      for(auto &entry:context.plugger.mixers())if(entry.first=="test-transition")plugin=std::dynamic_pointer_cast<Freior>(entry.second);
      require(bool(plugin),"builtin mixer identity");
#else
      plugin=std::make_shared<Freior>();std::string path=argv[3];require(plugin->open(path.data()),"open CPU mixer fixture");
#endif
      require(plugin->input_count()==2,"fixture mixer arity");auto instance=std::make_unique<FilterInstance>(plugin.get());
      require(instance && instance->prepare_frame(16,8),"prepare CPU mixer");
      std::vector<std::uint32_t>a(128,0xa4112233),b(128,0x557799bb);auto aa=a,bb=b;
      Frei0rFrame inputs[]={{a.data(),16,8},{b.data(),16,8}};const double clock=.123456789012345;
      auto *pixels=instance->process_frames_at(clock,inputs,2);require(pixels && a==aa && b==bb,"plugin input ownership");
      // BGRA host: first B, second G/R, first A. Last two words carry exact clock.
      require(pixels[3]==0xa4779933,"CPU plugin channel oracle");double actual;std::memcpy(&actual,pixels+126,sizeof(actual));
      require(actual==clock,"CPU plugin supplied timestamp");
      freej_engine::FrameStore first,second;
      first.publish(first.prepare(a.data(),{16,8,64,freej_engine::FrameFormat::rgba32}));
      second.publish(second.prepare(b.data(),{16,8,64,freej_engine::FrameFormat::rgba32}));
      auto native=valid;native.first=first.acquire();native.second=second.acquire();native.clock=std::chrono::nanoseconds(8);native.duration=std::chrono::nanoseconds(16);
      require(transition_scalar(plan_transition(native))[3]!=pixels[3],"plugin/native substitution control");
      native.plugin="test-transition";reject(native,"unsupported-mixer-plugin");
    }
#ifdef FREEJ_TRANSITION_GPU
    require(owner.transition_pipeline_builds()==1,"pipeline recreated per animated frame");
    const auto oldEpoch=observed.generation;require(owner.retire(),"retire transition device");
    observed=owner.start(Mode::vulkan);require(owner.state()==DeviceState::ready && observed.generation!=oldEpoch,"transition epoch retry");
    require(!owner.operate(oldEpoch,[](auto*){}),"old transition epoch admitted");
    auto retried=render_transition(owner,2,valid,true);require(bool(retried.token),"transition retry submit");
    std::vector<unsigned char> retryPixels;
    owner.operate(observed.generation,[&](auto*){auto &pool=owner.resources(observed.generation);require(pool.drain() && pool.read(retried.token,retryPixels) && pool.release(retried.token),"retry readback");pool.detach(2);});
    std::vector<unsigned char> retryExpected;
    for(auto word:transition_scalar(plan_transition(valid)))for(int shift:{16,8,0,24})retryExpected.push_back(word>>shift);
    require(retryPixels==retryExpected && owner.transition_pipeline_builds()==2,"stale transition pipeline or retry pixels");
    bool workerRejected=false;std::thread worker([&]{auto result=render_transition(owner,4,valid);workerRejected=!result.token && std::string(result.reason)=="owner-unavailable";});worker.join();
    require(workerRejected && owner.resource_stats().inflight==0,"worker transition admission");
    cache=Json::Object{{"firstEpochBuilds",1},{"totalBuilds",2},{"epochChanges",1},{"workerRejected",true}};
#endif
    frames.close();require(bool(frames),"write captures");std::ofstream summary(out/"results.json");
    summary<<Json(Json::Object{{"cases",cases},{"frames",int(count)},{"rejected",rejected},{"pluginCPU",true},{"device",device},{"cache",cache}}).dump()<<'\n';
    require(bool(summary),"write summary");std::cout<<"transition frames="<<count<<'\n';return 0;
  }catch(const std::exception&e){std::cerr<<e.what()<<'\n';return 1;}
}
