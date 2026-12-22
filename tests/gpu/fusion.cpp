#include "gpu/fusion.h"
#include "gpu/spatial.h"
#include "editor/json.h"
#include <frei0r_freej.h>
#include <filter_instance.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cstring>
#include <algorithm>
#include <limits>
#include <set>
#ifdef FREEJ_FREI0R_BUNDLED
#include <context.h>
#include <frei0r/bundle.h>
extern "C" const f0r_plugin_descriptor_t freej_transition_fixture;
struct PluggerTestAccess {static bool bind(Context &c){return c.plugger.register_builtin(&c,&freej_transition_fixture);}};
#endif
#ifdef FREEJ_FUSION_GPU
#include "gpu/fusion_gpu.h"
#endif
using namespace freej_gpu;using freej_edit::Json;
void require(bool ok,const char *why){if(!ok)throw std::runtime_error(why);}
freej_engine::FrameLease image(unsigned w,unsigned h) {
  freej_engine::FrameStore store;std::vector<std::uint32_t> pixels;
  for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)pixels.push_back((((x+y)%3?255u:0u)<<24)|(((x*71+y*13)&255)<<16)|(((x*17+y*97)&255)<<8)|((x*43+y*19)&255));
  auto frame=store.prepare(pixels.data(),{w,h,w*4,freej_engine::FrameFormat::rgba32});store.publish(frame);frame->timestamp=std::chrono::nanoseconds(123456789);return store.acquire();
}
ChainStep color(unsigned i) {ChainStep step;step.color.kind=Color(i%3);step.color.amount=i%3==0?0.12345:i%3==1?1.5:0.5;return step;}
int main(int argc,char **argv) {
  if(argc!=4)return 2;
  try {
    std::filesystem::path out(argv[1]);std::filesystem::create_directories(out);std::string control=argv[2];
    std::ofstream bytes(out/"frames.rgba",std::ios::binary);Json::Array cases,rejected;const char *mode="cpu-only";Json cache,device;
#ifdef FREEJ_FUSION_GPU
    DeviceOwner owner;mode=FREEJ_NATIVE_GPU_EFFECTS?"vulkan":"gpu-effects-disabled";
    if(FREEJ_NATIVE_GPU_EFFECTS){auto observation=owner.start(Mode::vulkan);if(owner.state()!=DeviceState::ready)return observation.state==ProbeState::no_device || observation.state==ProbeState::missing_loader?77:1;
      owner.operate(owner.generation(),[&](auto *gpu){device=Json::Object{{"driver",SDL_GetGPUDeviceDriver(gpu)}};});}
#endif
    std::shared_ptr<Freior> plugin;
#ifdef FREEJ_FREI0R_BUNDLED
    Context context;require(PluggerTestAccess::bind(context),"register fixture");for(auto &entry:context.plugger.mixers())if(entry.first=="test-transition")plugin=std::dynamic_pointer_cast<Freior>(entry.second);
#else
    plugin=std::make_shared<Freior>();std::string path=argv[3];require(plugin->open(path.data()),"open fixture");
#endif
    require(plugin && plugin->input_count()==2,"real arbitrary mixer fixture");
    std::set<std::uint64_t> identities;
    for(unsigned nominal:{17,31})for(int scenario=0;scenario<10;++scenario)for(bool fuse:{false,true}) {
      const unsigned w=scenario==3?(nominal==17?16:32):nominal;
      const unsigned h=scenario==3?(nominal==17?8:16):nominal==17?9:7;ChainInput input;input.frame=image(w,h);input.fuse=fuse;
      unsigned calls=0;std::unique_ptr<FilterInstance> instance;
      const auto boundary=[&](const freej_engine::FrameLease &frame) {
        ++calls;auto pixels=frame->pixels;
        if(scenario==3) {
          instance=std::make_unique<FilterInstance>(plugin.get());require(instance->prepare_frame(w,h),"prepare plugin");
          std::vector<std::uint32_t> second(w*h,0x55667788);const auto original=frame->pixels;
          Frei0rFrame sources[]={{frame->pixels.data(),w,h},{second.data(),w,h}};
          auto *result=instance->process_frames_at(.125,sources,2);require(result && frame->pixels==original,"plugin input ownership");
          if(control!="plugin")pixels.assign(result,result+w*h);
        }else if(scenario==4)pixels[0]^=0x00010203;
        else if(scenario==5)std::swap(pixels.front(),pixels.back());
        else if(scenario==6){SpatialInput spatial;spatial.frame=frame;spatial.radius=1;pixels=spatial_scalar(plan_spatial(spatial));}
        else {ColorInput key;key.frame=frame;key.kind=Color::chroma_key;key.threshold=1;pixels=color_scalar(plan_color(key));}
        return chain_frame(frame,pixels);
      };
      const unsigned firstCount=scenario==1?2:scenario==2?9:3;
      for(unsigned i=0;i<firstCount;++i)input.steps.push_back(color(i));
      if(scenario>=3 && scenario<=8) {
        input.steps.back().observe=true;ChainStep barrier;barrier.observe=true;
        if(scenario==8){barrier.color.kind=Color::chroma_key;barrier.color.threshold=64/255.;barrier.color.softness=128/255.;barrier.color.key={51/255.,102/255.,153/255.};}
        else {barrier.kind=ChainKind(scenario-2);barrier.cpu=boundary;}
        input.steps.push_back(barrier);for(unsigned i=0;i<3;++i)input.steps.push_back(color(i));
      }
      input.steps.back().observe=true;if(scenario==9)for(auto &step:input.steps)step.observe=true;
      if(control=="order")std::reverse(input.steps.begin(),input.steps.begin()+firstCount);
      // Preserve the declared observable boundary after the order mutation.
      if(control=="order" && scenario!=9){for(unsigned i=0;i<firstCount;++i)input.steps[i].observe=false;input.steps[firstCount-1].observe=true;}
      auto plan=plan_chain(input);require(bool(plan),plan.reason);
      if(scenario>=3 && scenario<=8) {
        auto unobserved=input;for(auto &step:unobserved.steps)step.observe=false;
        auto boundaries=plan_chain(unobserved);require(boundaries && boundaries.runs.size()==3,"barrier depended on observation");
        for(unsigned i=0;i<3;++i)require(boundaries.runs[i].first==(i==0?0:i==1?3:4) && boundaries.runs[i].count==(i==1?1:3) && boundaries.runs[i].cpu==(i==1 && scenario!=8),"unobserved barrier grouping");
      }
      Json::Array runs;for(auto run:plan.runs)runs.emplace_back(Json::Object{{"first",int(run.first)},{"count",int(run.count)},{"cpu",run.cpu}});
      std::uint64_t before=0,after=0;
#ifdef FREEJ_FUSION_GPU
      before=owner.fusion_stats().draws;auto result=chain_gpu(owner,1,input);after=owner.fusion_stats().draws;
#else
      auto result=chain_scalar(input);
#endif
      require(bool(result),result.reason);require(result.cpu_calls==unsigned(scenario>=3 && scenario<=7) && calls==result.cpu_calls,"boundary executed more than once");
      require(result.frame->timestamp==input.frame->timestamp && result.frame->source_incarnation!=input.frame->source_incarnation,"fresh materialization identity");
      Json::Array captures;
      for(const auto &[index,frame]:result.observed) {
        require(identities.insert(frame->source_incarnation).second,"materialization identity collision");
        const auto offset=bytes.tellp();for(auto word:frame->pixels)for(int shift:{16,8,0,24})bytes.put(word>>shift);
        captures.emplace_back(Json::Object{{"step",int(index)},{"offset",int(offset)},{"bytes",int(frame->pixels.size()*4)}});
      }
      cases.emplace_back(Json::Object{{"width",int(w)},{"height",int(h)},{"scenario",scenario},{"fused",fuse},{"draws",std::int64_t(after-before)},
        {"cpuCalls",int(result.cpu_calls)},{"runs",runs},{"captures",captures}});
    }
    // Validate later invalid steps before any earlier stateful callback.
    unsigned called=0;ChainInput valid;valid.frame=image(17,9);ChainStep barrier;barrier.kind=ChainKind::plugin;
    barrier.cpu=[&](auto frame){++called;return frame;};valid.steps={color(0),barrier,color(1)};
    auto reject=[&](ChainInput bad,const char *reason) {
      auto p=plan_chain(bad);require(!p && std::string(p.reason)==reason,"invalid plan");auto result=chain_scalar(bad);require(!result && called==0,"invalid plan executed callback");
#ifdef FREEJ_FUSION_GPU
      auto stats=owner.resource_stats();auto gpu=chain_gpu(owner,8,bad);require(!gpu && called==0 && owner.resource_stats().submitted==stats.submitted,"invalid GPU chain executed");
#endif
      rejected.emplace_back(reason);
    };
    auto bad=valid;bad.steps.back().color.amount=3;reject(bad,"color-parameter");bad=valid;bad.steps.back().color.amount=std::numeric_limits<double>::quiet_NaN();reject(bad,"color-parameter");
    bad=valid;bad.steps.clear();reject(bad,"chain-limit");bad=valid;bad.steps.resize(65,color(0));reject(bad,"chain-limit");
    bad=valid;bad.frame={};reject(bad,"chain-frame");bad=valid;bad.steps.back().kind=ChainKind(99);reject(bad,"chain-kind");
    bad=valid;bad.steps[1].cpu={};reject(bad,"chain-boundary");bad=valid;bad.steps[0].cpu=barrier.cpu;reject(bad,"chain-step");
    bad=valid;bad.steps.back().color.frame=valid.frame;reject(bad,"chain-step");
#ifdef FREEJ_FUSION_GPU
    auto leading=valid;leading.steps.erase(leading.steps.begin());
    auto invalidTarget=chain_gpu(owner,0,leading);require(!invalidTarget && std::string(invalidTarget.reason)=="invalid-target" && called==0,"invalid target executed boundary");
#endif
    // Failed output and exception stop once; never retry stateful work.
    auto failed=valid;failed.steps[1].cpu=[&](auto){++called;return freej_engine::FrameLease{};};auto result=chain_scalar(failed);require(!result && called==1,"failed callback replay");
    called=0;failed.steps[1].cpu=[&](auto)->freej_engine::FrameLease{++called;throw std::runtime_error("expected boundary failure");};
    try {chain_scalar(failed);throw std::logic_error("missing boundary throw");}catch(const std::runtime_error &e){require(std::string(e.what())=="expected boundary failure" && called==1,"exception callback replay");}
    // A closure with internal mutable state retains its original identity.
    auto stateful=valid;stateful.steps[1].cpu=[n=0](auto frame) mutable {auto p=frame->pixels;p[0]=++n;return chain_frame(frame,p);};
    stateful.steps.resize(2);auto a=chain_scalar(stateful),b=chain_scalar(stateful);require(a && b && a.frame->pixels[0]==1 && b.frame->pixels[0]==2,"callback state copied");
#ifdef FREEJ_FUSION_GPU
    if(FREEJ_NATIVE_GPU_EFFECTS) {
      require(owner.fusion_stats().pipeline_builds==1,"pipeline recreated");
      called=0;auto interrupted=valid;
      interrupted.steps[1].cpu=[&](auto frame){++called;owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation()).abort_submissions_for_test(1);});return frame;};
      auto stopped=chain_gpu(owner,11,interrupted);require(!stopped && std::string(stopped.reason)=="fusion-submit" && called==1,"GPU failure replayed boundary");const auto failureCalls=called;
      const auto first=owner.fusion_stats();
      std::vector<ColorInput> colors(3);for(unsigned i=0;i<3;++i)colors[i]=color(i).color;
      auto retained=render_color_run(owner,1,valid.frame,colors,true,false);require(bool(retained.token),retained.reason);
      auto alongside=chain_gpu(owner,1,valid);require(bool(alongside),alongside.reason);
      std::vector<unsigned char> retainedPixels,retainedExpected;auto expected=valid.frame;
      for(auto c:colors){c.frame=expected;expected=chain_frame(expected,color_scalar(plan_color(c)));}
      for(auto word:expected->pixels)for(int shift:{16,8,0,24})retainedExpected.push_back(word>>shift);
      owner.operate(owner.generation(),[&](auto*){auto &pool=owner.resources(owner.generation());require(pool.materialize(retained.token,retainedPixels) && pool.release(retained.token),"chain invalidated retained sibling token");});
      require(retainedPixels==retainedExpected,"retained sibling pixels");
      const auto beforeCancel=owner.fusion_stats();
      owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation()).abort_submissions_for_test(1);});
      auto token=render_color_run(owner,9,valid.frame,colors,true,false);require(!token.token && owner.fusion_stats().draws==beforeCancel.draws,"cancel published draw");
      owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation()).detach(9);});
      const auto old=owner.generation();require(owner.retire(),"retire");owner.start(Mode::vulkan);require(owner.state()==DeviceState::ready && owner.generation()!=old,"retry");
      token=render_color_run(owner,9,valid.frame,colors,true,false);require(bool(token.token),token.reason);
      owner.operate(owner.generation(),[&](auto*){auto &pool=owner.resources(owner.generation());require(pool.drain() && pool.release(token.token),"display token");pool.detach(9);});
      require(owner.resource_stats().download_bytes==0 && owner.fusion_stats().pipeline_builds==2,"display download/cache");
      cache=Json::Object{{"firstEpochBuilds",std::int64_t(first.pipeline_builds)},{"totalBuilds",std::int64_t(owner.fusion_stats().pipeline_builds)},{"displayDownloadBytes",std::int64_t(owner.resource_stats().download_bytes)},
        {"siblingPreserved",retainedPixels==retainedExpected},{"postFailureCalls",int(failureCalls)},{"postFailureReason",stopped.reason}};
    }else {auto stats=owner.resource_stats();require(stats.allocations==0 && stats.submitted==0,"disabled GPU side effects");cache=Json::Object{{"allocations",std::int64_t(stats.allocations)},{"submitted",std::int64_t(stats.submitted)}};}
#endif
    bytes.close();require(bool(bytes),"write captures");std::ofstream summary(out/"results.json");summary<<Json(Json::Object{{"cases",cases},{"rejected",rejected},{"frames",int(cases.size())},{"mode",mode},{"cache",cache},{"device",device}}).dump()<<'\n';require(bool(summary),"write summary");
  }catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
}
