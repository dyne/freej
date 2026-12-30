#include "gpu/spatial.h"
#include "editor/json.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <thread>
#ifdef FREEJ_SPATIAL_GPU
#include "gpu/spatial_gpu.h"
#endif
using namespace freej_gpu;
using freej_ops::Operation;
using freej_edit::Json;
void require(bool ok,const char *why){if(!ok)throw std::runtime_error(why);}
freej_engine::FrameLease image(unsigned w,unsigned h,int fixture) {
  auto frame=std::make_shared<freej_engine::Frame>();frame->layout={w,h,w*4,freej_engine::FrameFormat::rgba32};
  frame->generation=1;frame->source_incarnation=1+w*100000+h*100+fixture;
  for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
    std::uint32_t word=0x80112233;
    if(fixture==1)word=x==w/2 && y==h/2?0xffffffff:0;
    if(fixture==2)word=x==0 || y==0?0x7ff00f81:x==w-1 || y==h-1?0xff1957db:0x002f5f8f;
    if(fixture==3)word=(((x+y)%3?255u:0u)<<24)|(((x*71+y*13)&255)<<16)|(((x*17+y*97)&255)<<8)|((x*43+y*19)&255);
    frame->pixels.push_back(word);
  }return frame;
}
int convolution_matrix(const std::filesystem::path &out,bool reversed) {
  using freej_ops::Convolution;
  std::array<Convolution,8> kernels{};
  require(freej_ops::convolution_preset("sharpen",kernels[1]) &&
          freej_ops::convolution_preset("edge",kernels[2]),"missing convolution presets");
  kernels[3]={{-105,261,0,142,-185,0,73,99,-13},-1093};
  kernels[4].weights[4]=128;kernels[4].bias=128;
  kernels[5].weights[4]=-256;kernels[5].bias=-128;
  kernels[6]={{32767,0,0,0,0,0,0,0,0},2139127934};
  kernels[7]={{-32768,0,0,0,0,0,0,0,0},-2139127679};
  const char *mode="cpu-only";
#ifdef FREEJ_SPATIAL_GPU
  DeviceOwner owner;
  mode=FREEJ_NATIVE_GPU_EFFECTS?"vulkan":"gpu-effects-disabled";
  if(FREEJ_NATIVE_GPU_EFFECTS) {
    auto observed=owner.start(Mode::vulkan);
    if(owner.state()!=DeviceState::ready)
      return observed.state==ProbeState::no_device || observed.state==ProbeState::missing_loader?77:1;
  }
#endif
  std::filesystem::create_directories(out);
  std::ofstream bytes(out/"frames.rgba",std::ios::binary);
  Json::Array cases,rejected;
  for(auto [width,height]:{std::pair<unsigned,unsigned>{1,1},{1,9},{9,1},{17,9},{31,7},{16,16}})
    for(unsigned fixture:{0,2,3})
      for(unsigned k=0;k<kernels.size();++k) {
        SpatialInput input;
        input.frame=image(width,height,fixture);
        input.convolution=kernels[k];
        if(reversed)std::reverse(input.convolution->weights.begin(),input.convolution->weights.end());
        auto plan=plan_spatial(input);
        require(bool(plan),plan.reason);
        std::vector<unsigned char> data;
#ifdef FREEJ_SPATIAL_GPU
        const auto before=owner.spatial_stats();
        const auto submission=render_spatial(owner,1,input,true);
        if(FREEJ_NATIVE_GPU_EFFECTS) {
          require(bool(submission.token),submission.reason);
          require(owner.spatial_stats().draws==before.draws+1 &&
                  owner.spatial_stats().generations==before.generations,"wrong convolution draws");
          owner.operate(owner.generation(),[&](auto*) {
            auto &pool=owner.resources(owner.generation());
            require(pool.drain() && pool.read(submission.token,data) && pool.release(submission.token),"convolution observation");
            pool.detach(1);
          });
        } else require(!submission.token && std::string(submission.reason)=="gpu-effects-disabled","convolution disabled route");
        if(!FREEJ_NATIVE_GPU_EFFECTS)
#endif
          for(auto word:spatial_scalar(plan))for(int shift:{16,8,0,24})data.push_back(word>>shift);
        const auto offset=bytes.tellp();
        bytes.write(reinterpret_cast<const char*>(data.data()),data.size());
        cases.emplace_back(Json::Object{{"width",int(width)},{"height",int(height)},{"fixture",int(fixture)},
          {"kernel",int(k)},{"offset",int(offset)},{"bytes",int(data.size())}});
      }
  auto reject=[&](Convolution kernel,const char *label) {
    SpatialInput input;input.frame=image(9,1,3);input.convolution=kernel;
    const auto plan=plan_spatial(input);
    require(!plan && std::string(plan.reason)=="spatial-convolution" && spatial_scalar(plan).empty(),"unsafe convolution accepted");
#ifdef FREEJ_SPATIAL_GPU
    const auto before=owner.resource_stats();
    const auto submission=render_spatial(owner,1,input,true);
    const auto after=owner.resource_stats();
    require(!submission.token && std::string(submission.reason)=="spatial-convolution" &&
            before.allocations==after.allocations && before.submitted==after.submitted,"unsafe convolution submitted");
#endif
    rejected.emplace_back(label);
  };
  auto invalid=kernels[6];++invalid.bias;reject(invalid,"positive accumulator");
  invalid=kernels[7];--invalid.bias;reject(invalid,"negative accumulator");
  invalid=kernels[0];invalid.weights[4]=65536;reject(invalid,"weight narrowing");
  invalid=kernels[0];invalid.bias=INT32_MIN;reject(invalid,"bias magnitude");
  bytes.close();require(bool(bytes),"write convolution captures");
  std::ofstream summary(out/"results.json");
  summary<<Json(Json::Object{{"cases",cases},{"rejected",rejected},{"mode",mode}}).dump()<<'\n';
  require(bool(summary),"write convolution summary");
  return 0;
}
freej_engine::FrameLease glow_image(unsigned w,unsigned h,unsigned fixture) {
  auto frame=std::make_shared<freej_engine::Frame>();
  frame->layout={w,h,w*4,freej_engine::FrameFormat::rgba32};
  frame->generation=1;frame->source_incarnation=9000000+w*100000+h*100+fixture;
  for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x) {
    std::uint32_t pixel=0;
    if(fixture==0 && x==w/2 && y==h/2)pixel=0xffffffff;
    if(fixture==1 && x<2)pixel=0xffb08040;
    if(fixture==2) {
      if(x>=1 && x<5 && y>=1 && y<5)pixel=0x80ffffff;
      if(x>=3 && x<7 && y>=3 && y<7)freej_pixels::straight_over(pixel,0x8000ffff);
    }
    if(fixture==3)pixel=0x00ff9aff;
    frame->pixels.push_back(pixel);
  }
  return frame;
}
int glow_matrix(const std::filesystem::path &out) {
  const std::array<freej_ops::Glow,8> controls{{
    {1,192,48,255,0xffb05b},{8,192,48,255,0xffb05b},{4,192,48,255,0xffb05b},{8,192,0,255,0xffb05b},
    {4,192,48,173,0x49d7ff},{0,192,48,255,0xffb05b},{4,192,48,0,0xffb05b},{4,192,48,255,0xffb05b}}};
  constexpr std::array<unsigned,8> fixtures{0,0,1,1,2,2,2,3};
  const char *mode="cpu-only";
  Json residency;
#ifdef FREEJ_SPATIAL_GPU
  DeviceOwner owner;
  mode=FREEJ_NATIVE_GPU_EFFECTS?"vulkan":"gpu-effects-disabled";
  if(FREEJ_NATIVE_GPU_EFFECTS) {
    auto observed=owner.start(Mode::vulkan);
    if(owner.state()!=DeviceState::ready)
      return observed.state==ProbeState::no_device || observed.state==ProbeState::missing_loader?77:1;
    SpatialInput input;input.frame=glow_image(16,16,2);input.glow=controls[4];
    std::uint64_t warmAllocations=0,uploaded=0,resident=0;
    for(unsigned i=0;i<32;++i) {
      const auto submitted=render_spatial(owner,3,input,false);require(bool(submitted.token),submitted.reason);
      owner.operate(owner.generation(),[&](auto*) {
        auto &pool=owner.resources(owner.generation());
        require(pool.drain() && pool.release(submitted.token),"glow reuse release");
        const auto stats=pool.stats();
        if(!i){warmAllocations=stats.allocations;uploaded=pool.uploads().upload_bytes;resident=stats.bytes;}
        require(stats.allocations==warmAllocations && stats.bytes==resident &&
                pool.uploads().upload_bytes==uploaded && stats.download_bytes==0,"glow reuse plateau");
      });
    }
    require(owner.spatial_stats().draws==128,"glow display passes");
    residency=Json::Object{{"frames",32},{"draws",128},{"uploaded",std::int64_t(uploaded)},
                          {"resident",std::int64_t(resident)},{"allocations",std::int64_t(warmAllocations)},{"downloads",0}};
  }
#endif
  std::filesystem::create_directories(out);
  std::ofstream bytes(out/"frames.rgba",std::ios::binary);
  Json::Array cases,rejected;
  for(auto [width,height]:{std::pair<unsigned,unsigned>{16,16},{17,9},{1,9},{9,1}})
    for(unsigned k=0;k<controls.size();++k) {
      SpatialInput input;input.frame=glow_image(width,height,fixtures[k]);input.glow=controls[k];
      auto plan=plan_spatial(input);require(bool(plan),plan.reason);
      std::vector<unsigned char> data;
#ifdef FREEJ_SPATIAL_GPU
      const auto before=owner.spatial_stats();
      const auto submission=render_spatial(owner,1,input,true);
      if(FREEJ_NATIVE_GPU_EFFECTS) {
        const unsigned draws=!controls[k].gain?1:controls[k].radius?4:2;
        require(bool(submission.token),submission.reason);
        require(owner.spatial_stats().draws==before.draws+draws,"wrong glow draws");
        owner.operate(owner.generation(),[&](auto*) {
          auto &pool=owner.resources(owner.generation());
          require(pool.drain() && pool.read(submission.token,data) && pool.release(submission.token),"glow observation");
          pool.detach(1);
        });
      } else require(!submission.token && std::string(submission.reason)=="gpu-effects-disabled","glow disabled route");
      if(!FREEJ_NATIVE_GPU_EFFECTS)
#endif
        for(auto word:spatial_scalar(plan))for(int shift:{16,8,0,24})data.push_back(word>>shift);
      const auto offset=bytes.tellp();
      bytes.write(reinterpret_cast<const char*>(data.data()),data.size());
      cases.emplace_back(Json::Object{{"width",int(width)},{"height",int(height)},{"fixture",int(fixtures[k])},
                        {"case",int(k)},{"offset",int(offset)},{"bytes",int(data.size())}});
    }
  for(const auto glow:{freej_ops::Glow{9,192,48,255,0xffb05b},freej_ops::Glow{4,192,48,256,0xffb05b},
                       freej_ops::Glow{4,192,48,255,0x1000000}}) {
    SpatialInput input;input.frame=glow_image(16,16,0);input.glow=glow;
    const auto plan=plan_spatial(input);
    require(!plan && spatial_scalar(plan).empty() && std::string(plan.reason)=="spatial-glow","invalid glow admitted");
    rejected.emplace_back(plan.reason);
  }
#ifdef FREEJ_SPATIAL_GPU
  if(FREEJ_NATIVE_GPU_EFFECTS) {
    require(owner.retire(),"glow reuse retire");
    owner.start(Mode::vulkan);require(owner.state()==DeviceState::ready,"glow budget device");
    owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation(),2*16*16*4-1);});
    SpatialInput input;input.frame=glow_image(16,16,0);input.glow=controls[1];
    const auto denied=render_spatial(owner,1,input,false);
    require(!denied.token && std::string(denied.reason)=="byte-budget" &&
            owner.resource_stats().allocations==0 && owner.resource_stats().submitted==0,"glow budget preflight");
    rejected.emplace_back(denied.reason);
  }
#endif
  bytes.close();require(bool(bytes),"write glow captures");
  std::ofstream summary(out/"results.json");
  summary<<Json(Json::Object{{"cases",cases},{"rejected",rejected},{"mode",mode},{"residency",residency}}).dump()<<'\n';
  require(bool(summary),"write glow summary");
  return 0;
}
int main(int argc,char **argv) {
  if(argc!=3)return 2;
  try {
    const std::string control=argv[2];std::filesystem::path out(argv[1]);std::filesystem::create_directories(out);
    if(control=="convolution" || control=="convolution-reversed")
      return convolution_matrix(out,control=="convolution-reversed");
    if(control=="glow")return glow_matrix(out);
    std::ofstream bytes(out/"frames.rgba",std::ios::binary);Json::Array cases,rejected;Json memory,device,cache;const char *mode="cpu-only";
#ifdef FREEJ_SPATIAL_GPU
    DeviceOwner owner;mode=FREEJ_NATIVE_GPU_EFFECTS?"vulkan":"gpu-effects-disabled";
    if(FREEJ_NATIVE_GPU_EFFECTS) {
      auto observed=owner.start(Mode::vulkan);
      if(owner.state()!=DeviceState::ready)return observed.state==ProbeState::no_device || observed.state==ProbeState::missing_loader?77:1;
      owner.operate(owner.generation(),[&](auto *gpu){auto props=SDL_GetGPUDeviceProperties(gpu);
        device=Json::Object{{"driver",SDL_GetGPUDeviceDriver(gpu)},{"device",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_NAME_STRING,"unknown")}};});
      SpatialInput generated;generated.source=Operation::checker;generated.width=17;generated.height=9;generated.radius=8;generated.value=0xff123456;
      std::uint64_t warmAlloc=0,warmBytes=0;
      for(int tick=0;tick<512;++tick) {
        generated.clock=std::chrono::milliseconds(tick);generated.value+=17;
        auto a=render_spatial(owner,77,generated,false);require(bool(a.token),a.reason);
        owner.operate(owner.generation(),[&](auto*){auto &pool=owner.resources(owner.generation());require(pool.drain() && pool.release(a.token),"steady release");
          auto stats=pool.stats();if(!tick){warmAlloc=stats.allocations;warmBytes=stats.bytes;}
          require(stats.bytes==17*9*4*2 && stats.bytes==warmBytes && stats.allocations==warmAlloc && pool.uploads().upload_bytes==0 && stats.download_bytes==0,"generated scratch plateau");});
      }
      owner.operate(owner.generation(),[&](auto*){auto &pool=owner.resources(owner.generation());pool.hold_completions(true);});
      auto a=render_spatial(owner,77,generated,false);require(bool(a.token),a.reason);
      owner.operate(owner.generation(),[&](auto*){auto &pool=owner.resources(owner.generation());require(pool.drain(),"held fence wait");pool.detach(77);
        const auto held=pool.stats();require(held.bytes==warmBytes && held.inflight==1,"scratch retired before fence");
        pool.hold_completions(false);pool.poll();const auto retired=pool.stats();
        require(retired.bytes==0 && retired.inflight==0 && retired.allocations==retired.releases && retired.fences==retired.fence_releases,"scratch retirement");
        memory=Json::Object{{"frames",std::int64_t(owner.spatial_stats().generations)},{"warmAllocations",std::int64_t(warmAlloc)},{"warmBytes",std::int64_t(warmBytes)},
          {"heldBytes",std::int64_t(held.bytes)},{"retiredBytes",std::int64_t(retired.bytes)},{"allocations",std::int64_t(retired.allocations)},
          {"releases",std::int64_t(retired.releases)},{"uploadBytes",std::int64_t(pool.uploads().upload_bytes)},{"downloadBytes",std::int64_t(retired.download_bytes)}};
      });
      const auto beforeCancel=owner.spatial_stats();
      owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation()).abort_submissions_for_test(1);});
      auto cancelled=render_spatial(owner,77,generated,false);
      require(!cancelled.token && std::string(cancelled.reason)=="spatial-submit" &&
        owner.spatial_stats().draws==beforeCancel.draws && owner.spatial_stats().generations==beforeCancel.generations,"cancel published draw counters");
      owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation()).detach(77);});
    }
#endif
    for(auto extent:{std::pair<unsigned,unsigned>{1,1},{1,9},{9,1},{17,9},{31,7},{16,16}})
    for(int fixture=0;fixture<7;++fixture) {
    // Keep the historical blur matrix and add matched direct browser vectors.
    if((extent.first==16)!=(fixture>=5))continue;
    const unsigned maxRadius=fixture>=5?0:8;
    const int variants=fixture==4?12:fixture>=5?32:1;
    for(unsigned radius=0;radius<=maxRadius;++radius)for(int variant=0;variant<variants;++variant) {
      SpatialInput input;input.radius=radius;
      if(fixture>=4) {
        input.source=fixture==6?Operation::solid:Operation::checker;
        input.width=extent.first;input.height=extent.second;
        if(fixture>=5) {
          constexpr std::int64_t clocks[]={0,255999999,256000000,256000000,257000000,999999,1000000,0};
          constexpr std::uint32_t values[]={0,0xffffffff,0x00105a33,0x3f123400};
          input.clock=std::chrono::nanoseconds(clocks[variant%8]);input.value=values[variant/8];
        } else {
        constexpr std::int64_t clocks[]={0,1000000,1000000,2000000,INT64_MAX,0};
        input.clock=std::chrono::nanoseconds(clocks[variant%6]);input.value=variant/6?0xff3ea761:0x00917a23;
        }
      }else input.frame=image(extent.first,extent.second,fixture);
      auto changed=input;
      if(control=="radius")changed.radius=0;
      if(control=="clock" && input.generates())changed.clock=std::chrono::nanoseconds(input.clock.count()==INT64_MAX?0:input.clock.count()+1000000);
      if(control=="seed" && input.generates())changed.value^=0x00110105;
      auto plan=plan_spatial(input);require(bool(plan),plan.reason);
      int sum=plan.weights[0];for(int i=1;i<9;++i)sum+=2*plan.weights[i];require(sum==16384,"kernel normalization");
      std::vector<unsigned char> data;
#ifdef FREEJ_SPATIAL_GPU
      std::uint64_t uploaded = 0;
      if(FREEJ_NATIVE_GPU_EFFECTS && input.generates())
        owner.operate(owner.generation(),[&](auto*){uploaded=owner.resources(owner.generation()).uploads().upload_bytes;});
      auto a=render_spatial(owner,1,changed,true);
      if(!FREEJ_NATIVE_GPU_EFFECTS)require(!a.token && std::string(a.reason)=="gpu-effects-disabled","disabled admission");
      else {require(bool(a.token),a.reason);owner.operate(owner.generation(),[&](auto*){auto &pool=owner.resources(owner.generation());require(pool.drain() && pool.read(a.token,data) && pool.release(a.token),"fixture readback");pool.detach(1);});}
      if(FREEJ_NATIVE_GPU_EFFECTS && input.generates())
        owner.operate(owner.generation(),[&](auto*){
          require(owner.resources(owner.generation()).uploads().upload_bytes==uploaded,"generator uploaded source pixels");
        });
      if(!FREEJ_NATIVE_GPU_EFFECTS)
#endif
      for(auto word:spatial_scalar(plan_spatial(changed)))for(int shift:{16,8,0,24})data.push_back(word>>shift);
      if(control=="hidden")for(std::size_t i=0;i<data.size();i+=4)if(!data[i+3])data[i]=data[i+1]=data[i+2]=0;
      const auto offset=bytes.tellp();bytes.write(reinterpret_cast<char*>(data.data()),data.size());
      Json::Array weights;for(int value:plan.weights)weights.emplace_back(value);
      cases.emplace_back(Json::Object{{"width",int(extent.first)},{"height",int(extent.second)},{"fixture",fixture},{"radius",int(radius)},
        {"variant",variant},{"clock",std::int64_t(input.clock.count())},{"seed",std::int64_t(input.value)},
        {"weights",weights},{"offset",int(offset)},{"bytes",int(data.size())}});
    }
    }
    SpatialInput valid;valid.source=Operation::checker;valid.width=17;valid.height=9;valid.radius=4;valid.value=0xff123456;
    auto reject=[&](SpatialInput input,const char *reason) {
      auto plan=plan_spatial(input);require(!plan && std::string(plan.reason)==reason && spatial_scalar(plan).empty(),"invalid scalar admission");
#ifdef FREEJ_SPATIAL_GPU
      auto before=owner.resource_stats();auto a=render_spatial(owner,3,input,true);auto after=owner.resource_stats();
      require(!a.token && std::string(a.reason)==reason && before.bytes==after.bytes && before.allocations==after.allocations && before.submitted==after.submitted,"invalid GPU side effects");
#endif
      rejected.emplace_back(reason);
    };
    auto bad=valid;bad.radius=9;reject(bad,"spatial-radius");bad.radius=~0u;reject(bad,"spatial-radius");
    bad=valid;bad.clock=std::chrono::nanoseconds(-1);reject(bad,"spatial-clock");bad=valid;bad.plugin="directory:blur.so";reject(bad,"unsupported-effect-plugin");
    bad=valid;bad.frame=image(17,9,0);reject(bad,"spatial-source");bad=valid;bad.source={};reject(bad,"spatial-frame");
    for(unsigned w:{0,8193,8192}){bad=valid;bad.width=w;bad.height=w==8192?8192:9;reject(bad,"spatial-extents");}
    bad=valid;bad.height=0;reject(bad,"spatial-extents");
    for(int field=0;field<6;++field) {
      auto f=std::make_shared<freej_engine::Frame>(*image(17,9,3));
      if(field==0)f->layout.stride_bytes+=4;if(field==1)f->layout.format=freej_engine::FrameFormat::bgra32;
      if(field==2)f->pixels.pop_back();if(field==3)f->generation=0;if(field==4)f->source_incarnation=0;
      bad={};bad.frame=f;if(field==5)bad.width=17;reject(bad,field==5?"spatial-source":"spatial-frame");
    }
    auto forged=plan_spatial(valid);forged.weights[0]=0;require(spatial_scalar(forged).empty(),"forged weights");
    forged=plan_spatial(valid);++forged.phase;require(spatial_scalar(forged).empty(),"forged clock");
#ifdef FREEJ_SPATIAL_GPU
    if(FREEJ_NATIVE_GPU_EFFECTS) {
      const auto first=owner.spatial_stats();require(first.pipeline_builds==3,"parameter pipeline rebuild");
      bool rejectedWorker=false;std::thread worker([&]{auto a=render_spatial(owner,9,valid);rejectedWorker=!a.token && std::string(a.reason)=="owner-unavailable";});worker.join();require(rejectedWorker,"worker admission");
      const auto oldEpoch=owner.generation();require(owner.retire(),"retire");owner.start(Mode::vulkan);require(owner.state()==DeviceState::ready && owner.generation()!=oldEpoch,"retry epoch");
      owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation(),17*9*4*2-1);});
      auto a=render_spatial(owner,3,valid,false);require(!a.token && std::string(a.reason)=="byte-budget" && owner.resource_stats().allocations==0,"scratch budget preflight");
      const bool budgetRejected=!a.token && std::string(a.reason)=="byte-budget";
      require(owner.retire(),"budget retire");owner.start(Mode::vulkan);require(owner.state()==DeviceState::ready,"allocation epoch");
      owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation()).fail_allocation_after(1);});
      a=render_spatial(owner,3,valid,false);require(!a.token && std::string(a.reason)=="scratch-allocation" && owner.resource_stats().bytes==0 && owner.resource_stats().submitted==0,"scratch allocation rollback");
      const auto rollback=owner.resource_stats();
      owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation()).fail_allocation_after(-1);});
      a=render_spatial(owner,3,valid,true);require(bool(a.token),a.reason);std::vector<unsigned char> actual,expected;
      for(auto word:spatial_scalar(plan_spatial(valid)))for(int shift:{16,8,0,24})expected.push_back(word>>shift);
      owner.operate(owner.generation(),[&](auto*){auto &pool=owner.resources(owner.generation());require(pool.drain() && pool.read(a.token,actual) && pool.release(a.token),"retry capture");pool.detach(3);});
      require(actual==expected && owner.spatial_stats().pipeline_builds==6,"retry pixels/cache");
      cache=Json::Object{{"firstEpochBuilds",std::int64_t(first.pipeline_builds)},{"totalBuilds",std::int64_t(owner.spatial_stats().pipeline_builds)},
        {"drawsBeforeRetry",std::int64_t(first.draws)},{"generatedBeforeRetry",std::int64_t(first.generations)},{"workerRejected",rejectedWorker},{"budgetRejected",budgetRejected},
        {"rollbackBytes",std::int64_t(rollback.bytes)},{"rollbackAllocations",std::int64_t(rollback.allocations)},{"rollbackReleases",std::int64_t(rollback.releases)}};
    } else {auto stats=owner.resource_stats();require(stats.allocations==0 && stats.submitted==0 && owner.spatial_stats().pipeline_builds==0,"disabled resources");
      cache=Json::Object{{"allocations",std::int64_t(stats.allocations)},{"submitted",std::int64_t(stats.submitted)},{"totalBuilds",std::int64_t(owner.spatial_stats().pipeline_builds)}};}
#endif
    bytes.close();require(bool(bytes),"write captures");std::ofstream summary(out/"results.json");
    summary<<Json(Json::Object{{"cases",cases},{"frames",int(cases.size())},{"rejected",rejected},{"device",device},{"mode",mode},{"cache",cache},{"memory",memory}}).dump()<<'\n';require(bool(summary),"write summary");
  }catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
}
