#include "gpu/color.h"
#include "editor/json.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <thread>
#ifdef FREEJ_COLOR_GPU
#include "gpu/color_gpu.h"
#endif
using namespace freej_gpu;
using freej_edit::Json;
void require(bool ok,const char *why){if(!ok)throw std::runtime_error(why);}
freej_engine::FrameLease image(unsigned w) {
  auto frame=std::make_shared<freej_engine::Frame>();
  frame->layout={w,3,w*4,freej_engine::FrameFormat::rgba32};frame->generation=1;frame->source_incarnation=1;
  for(unsigned y=0;y<3;++y)for(unsigned x=0;x<w;++x) {
    unsigned r=x%256,g=y==1?255:(x*17)%256,b=y==1?0:(x*73)%256;
    if(y==2){r=51+x%205;g=102;b=153;}
    unsigned a=y==0?0:y==1?127:255;
    frame->pixels.push_back((a<<24)|(r<<16)|(g<<8)|b);
  }return frame;
}
int main(int argc,char **argv) {
  if(argc!=3)return 2;
  try {
    std::filesystem::path out(argv[1]);std::filesystem::create_directories(out);std::string control=argv[2];
    std::ofstream bytes(out/"frames.rgba",std::ios::binary);Json::Array cases,rejected;Json device,cache;const char *mode="cpu-only";
#ifdef FREEJ_COLOR_GPU
    DeviceOwner owner;
    mode=FREEJ_NATIVE_GPU_EFFECTS?"vulkan":"gpu-effects-disabled";
    if(FREEJ_NATIVE_GPU_EFFECTS) {
      auto observed=owner.start(Mode::vulkan);
      if(owner.state()!=DeviceState::ready)return observed.state==ProbeState::no_device || observed.state==ProbeState::missing_loader?77:1;
      owner.operate(owner.generation(),[&](auto *gpu){auto props=SDL_GetGPUDeviceProperties(gpu);
        device=Json::Object{{"driver",SDL_GetGPUDeviceDriver(gpu)},{"device",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_NAME_STRING,"unknown")}};});
    }
#endif
    unsigned count=0;
    for(unsigned w:{1,17,257})for(int kind=0;kind<4;++kind)for(int variant=0;variant<9;++variant)for(int keyid=0;keyid<(kind==3?2:1);++keyid) {
      ColorInput input;input.frame=image(w);input.kind=Color(kind);
      const double brightness[]={-1,-0.5,-0.5/255,0.5/255,0,0.12345,0.5,0.75,1};
      const double scale[]={0,0.5/256,0.5,255.5/256,1,1.0001,1.5,1.75,2};
      input.amount=kind==0?brightness[variant]:scale[variant];
      if(kind==3){input.amount=0;input.threshold=(variant%3)*32/255.0;input.softness=(variant/3)*64/255.0;}
      if(keyid)input.key={51/255.,102/255.,153/255.};
      auto changed=input;
      if(control=="neutral" && kind<3)changed.amount=kind==0?0:1;
      if(control=="key" && kind==3)changed.threshold=std::min(1.0,changed.threshold+1/255.0);
      if(control=="key-order" && kind==3)std::swap(changed.key[0],changed.key[2]);
      auto plan=plan_color(input);require(bool(plan),plan.reason);
      std::vector<unsigned char> data;
#ifdef FREEJ_COLOR_GPU
      auto admitted=render_color(owner,1,changed,true);
      if(!FREEJ_NATIVE_GPU_EFFECTS) {
        require(!admitted.token && std::string(admitted.reason)=="gpu-effects-disabled","disabled effect admitted");
        require(owner.color_pipeline_builds()==0 && owner.resource_stats().allocations==0,"disabled allocation");
      } else {
        require(bool(admitted.token),admitted.reason);
        owner.operate(owner.generation(),[&](auto*){auto &pool=owner.resources(owner.generation());
          require(pool.drain() && pool.read(admitted.token,data) && pool.release(admitted.token),"color readback");pool.detach(1);});
      }
      if(!FREEJ_NATIVE_GPU_EFFECTS)
#endif
      for(auto word:color_scalar(plan_color(changed)))for(int shift:{16,8,0,24})data.push_back(word>>shift);
      if(control=="hidden")for(std::size_t i=0;i<data.size();i+=4)if(!data[i+3])data[i]=data[i+1]=data[i+2]=0;
      const auto offset=bytes.tellp();bytes.write(reinterpret_cast<char*>(data.data()),data.size());
      cases.emplace_back(Json::Object{{"width",int(w)},{"kind",kind},{"variant",variant},{"keyid",keyid},{"offset",int(offset)},{"bytes",int(data.size())}});++count;
    }
    ColorInput valid;valid.frame=image(17);
    auto reject=[&](ColorInput input,const char *reason) {
      auto plan=plan_color(input);require(!plan && std::string(plan.reason)==reason,"invalid reason");
      require(color_scalar(plan).empty(),"invalid scalar output");
#ifdef FREEJ_COLOR_GPU
      const auto before=owner.resource_stats();auto admitted=render_color(owner,2,input,true);auto after=owner.resource_stats();
      require(!admitted.token && std::string(admitted.reason)==reason && before.bytes==after.bytes && before.allocations==after.allocations && before.submitted==after.submitted,"invalid GPU side effects");
#endif
      rejected.emplace_back(reason);
    };
    auto bad=valid;bad.frame={};reject(bad,"color-frame");
    bad=valid;bad.kind=Color(99);reject(bad,"color-kind");
    bad=valid;bad.plugin="directory:brightness.so";reject(bad,"unsupported-effect-plugin");
    for(double value:{-2.,3.,std::numeric_limits<double>::quiet_NaN(),std::numeric_limits<double>::infinity(),-std::numeric_limits<double>::infinity()}) {
      bad=valid;bad.amount=value;reject(bad,"color-parameter");
      bad=valid;bad.threshold=value;reject(bad,"color-parameter");
      bad=valid;bad.softness=value;reject(bad,"color-parameter");
      for(int c=0;c<3;++c){bad=valid;bad.key[c]=value;reject(bad,"color-parameter");}
    }
    for(int field=0;field<8;++field) {
      auto f=std::make_shared<freej_engine::Frame>(*valid.frame);
      if(field==0)f->layout.width=0;
      if(field==1)f->layout.height=8193;
      if(field==2)f->layout.stride_bytes+=4;
      if(field==3)f->layout.format=freej_engine::FrameFormat::bgra32;
      if(field==4)f->pixels.pop_back();
      if(field==5)f->generation=0;
      if(field==6)f->source_incarnation=0;
      if(field==7){f->layout.width=8192;f->layout.height=8192;}
      bad=valid;bad.frame=f;reject(bad,"color-frame");
    }
    auto forged=plan_color(valid);forged.uniform[1]=100;require(color_scalar(forged).empty(),"forged plan");
    forged=plan_color(valid);++forged.width;require(color_scalar(forged).empty(),"forged extent");
    // Fixed vectors exercise rounding at negative half ties and saturated luma.
    auto f=std::make_shared<freej_engine::Frame>(*image(1));f->pixels={0x00102030,0x80ff0000,0xff00ff00};
    valid.frame=f;valid.kind=Color::saturation;valid.amount=0;
    require(color_scalar(plan_color(valid))==std::vector<std::uint32_t>({0x001d1d1d,0x804d4d4d,0xff959595}),"fixed luma vectors");
    valid.kind=Color::contrast;valid.amount=0;
    require(color_scalar(plan_color(valid))==std::vector<std::uint32_t>({0x00808080,0x80808080,0xff808080}),"fixed contrast vectors");
#ifdef FREEJ_COLOR_GPU
    if(FREEJ_NATIVE_GPU_EFFECTS) {
      require(owner.color_pipeline_builds()==1,"parameter pipeline rebuild");
      const auto firstBuilds=owner.color_pipeline_builds(),firstEpoch=owner.generation();
      bool rejectedWorker=false;std::thread worker([&]{auto a=render_color(owner,3,valid);rejectedWorker=!a.token && std::string(a.reason)=="owner-unavailable";});worker.join();require(rejectedWorker,"worker admission");
      require(owner.retire(),"retire");owner.start(Mode::vulkan);require(owner.state()==DeviceState::ready,"retry");
      require(owner.generation()!=firstEpoch,"stale retry epoch");
      auto a=render_color(owner,3,valid,false);require(bool(a.token),a.reason);
      owner.operate(owner.generation(),[&](auto*){auto &pool=owner.resources(owner.generation());require(pool.drain() && pool.release(a.token),"display token");pool.detach(3);});
      require(owner.color_pipeline_builds()==2 && owner.resource_stats().download_bytes==0,"epoch pipeline/display downloads");
      const auto displayBytes=owner.resource_stats().download_bytes;
      a=render_color(owner,3,valid,true);require(bool(a.token),a.reason);
      std::vector<unsigned char> retryPixels,expected;
      for(auto word:color_scalar(plan_color(valid)))for(int shift:{16,8,0,24})expected.push_back(word>>shift);
      owner.operate(owner.generation(),[&](auto*){auto &pool=owner.resources(owner.generation());require(pool.drain() && pool.read(a.token,retryPixels) && pool.release(a.token),"retry capture");pool.detach(3);});
      require(retryPixels==expected,"retry pixels");
      cache=Json::Object{{"firstEpochBuilds",std::int64_t(firstBuilds)},{"totalBuilds",std::int64_t(owner.color_pipeline_builds())},
        {"epochChanges",int(owner.generation()!=firstEpoch)},{"workerRejected",rejectedWorker},{"displayDownloadBytes",std::int64_t(displayBytes)}};
    }
    else {
      const auto stats=owner.resource_stats();require(stats.allocations==0 && stats.submitted==0,"disabled resources");
      cache=Json::Object{{"totalBuilds",std::int64_t(owner.color_pipeline_builds())},{"allocations",std::int64_t(stats.allocations)},{"submitted",std::int64_t(stats.submitted)}};
    }
#endif
    bytes.close();require(bool(bytes),"write captures");std::ofstream summary(out/"results.json");
    summary<<Json(Json::Object{{"cases",cases},{"rejected",rejected},{"frames",int(count)},{"device",device},{"mode",mode},{"cache",cache}}).dump()<<'\n';require(bool(summary),"write summary");
  }catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
}
