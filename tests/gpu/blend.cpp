#include "gpu/device_owner.h"
#include "gpu/resources.h"
#include "gpu/placement.h"
#include "replay_fixture.h"
#include <blitter.h>
#include <sdl_screen.h>
#include <mixer.h>
#include <fastmemcpy.h>
#include <bit>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
using namespace freej_gpu;
using freej_gpu_test::require;
using freej_edit::Json;
namespace {
struct Tile:freej_gpu_test::Tile {using freej_gpu_test::Tile::Tile;using Layer::publish_frame;};
constexpr int w=17,h=7;
constexpr std::uint32_t background=0x8000fcafu;
std::vector<unsigned char> capture(SdlScreen &screen) {
  std::vector<unsigned char> bytes;
  auto *data=static_cast<const std::uint32_t*>(screen.get_surface());
  for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
    auto word=data[y*(screen.sdl_screen->pitch/4)+x];
    bytes.insert(bytes.end(),{static_cast<unsigned char>(word>>16),static_cast<unsigned char>(word>>8),
      static_cast<unsigned char>(word),static_cast<unsigned char>(word>>24)});
  }return bytes;
}
void set_alpha(Parameter &param,unsigned alpha,bool ordinary=false) {
  double requested=ordinary?0.5:std::bit_cast<double>((std::uint64_t(0x40600000)<<32)|std::bit_cast<std::uint32_t>(float(alpha)))/255;
  const double initial=requested;
  for(int n=0;n<64;++n) {
    require(param.set(&requested),"ordinary Parameter::set");
    float live;std::memcpy(&live,param.value,sizeof(live));
    if(std::isfinite(live) && live>=0 && live<256 && unsigned(live)==alpha)return;
    requested=initial;
    for(int k=0;k<=n/2;++k)requested=std::nextafter(requested,n%2?0.:1.);
  }throw std::runtime_error("unable to construct defined live ALPHA parameter");
}
}
int main(int argc,char **argv) {
  if(argc!=3)return 2;
  try {
    const std::filesystem::path output(argv[1]);std::filesystem::create_directories(output);
    const std::string control=argv[2];find_best_memcpy();
    DeviceOwner owner;const auto observed=owner.start(Mode::vulkan);
    if(owner.state()!=DeviceState::ready)return observed.state==ProbeState::no_device || observed.state==ProbeState::missing_loader?77:1;
    const auto epoch=observed.generation;
    require(blend_profile()>=0,"SDL blend arithmetic unqualified");
    Json::Array cases;unsigned frames=0,scenarios=0,failures=0;
    std::ofstream cpuFrames(output/"frames.cpu",std::ios::binary),gpuFrames(output/"frames.rgba",std::ios::binary);
    Json deviceInfo;
    require(owner.operate(epoch,[&](auto *device) {
    const auto props=SDL_GetGPUDeviceProperties(device);
    deviceInfo=Json::Object{{"driver",SDL_GetGPUDeviceDriver(device)},
      {"device",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_NAME_STRING,"unknown")},
      {"driverName",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING,"unknown")}};
    PlacementRenderer renderer(device);
    for(const char *operation:{"SDL","ALPHA","SRCALPHA"})for(unsigned alpha:{0,1,127,128,254,255})
    for(int sourceWidth:{1,3,4,5,8,9,17})for(unsigned opacity:{0,1,127,254,255}) {
      if(control!="normal" && (std::string(operation)!="ALPHA" || alpha!=128 || sourceWidth!=5 || opacity!=127))continue;
      // Eight-layer stacks exercise accumulation; two-layer stacks isolate modes.
      const unsigned layers=sourceWidth==17?8:2;
      std::vector<std::uint32_t> padded((w+3)*h,0x19a7c35e);
      SdlScreen screen(true);require(screen.init(w,h,32),"CPU viewport");
      if(opacity==127) {
        SDL_DestroySurface(screen.sdl_screen);
        screen.sdl_screen=SDL_CreateSurfaceFrom(w,h,freej_mixer::pixel_format(),padded.data(),(w+3)*4);
        require(bool(screen.sdl_screen),"padded CPU target");screen.geo.bytewidth=(w+3)*4;
      }
      require(SDL_FillSurfaceRect(screen.sdl_screen,nullptr,background),"CPU initial half alpha");
      std::vector<std::unique_ptr<Tile>> tiles;
      for(unsigned n=0;n<layers;++n) {
        auto tile=std::make_unique<Tile>(n+1,sourceWidth,5,false);
        require(screen.add_layer(tile.get()),"attach layer");
        tile->publish(0);
        for(int y=0;y<5;++y)for(int x=0;x<sourceWidth;++x) {
          constexpr unsigned edge[]={0,1,127,128,254,255};
          const unsigned a=edge[(x+y*sourceWidth+n)%6];
          tile->input[y*(tile->input_stride/4)+x]=(a<<24)|
            (((247+x*17+n*31)&255)<<16)|(((x*61+y*37+n*11)&255)<<8)|((64+y*19+n*7)&255);
          if(y==2 && (x==0 || x==sourceWidth/2))tile->input[y*(tile->input_stride/4)+x]=0x00ff0000;
        }
        tile->geo.bytewidth=tile->input_stride;tile->publish_frame(tile->input.data());
        tile->geo.bytewidth=freej_engine::FrameAccess::layer(*tile)->layout.stride_bytes;
        const bool defaultCopy=std::string(operation)=="SDL" && n==0;
        if(defaultCopy)require(tile->current_blit && std::string(tile->current_blit->name)=="SDL","default live copy");
        else require(tile->set_blit(operation),"select live mode");
        if(std::string(operation)=="ALPHA")set_alpha(*tile->current_blit->parameters.begin(),alpha,alpha==0);
        // Alternating negative and right-edge placement changes the clipped tail.
        const int x=n%2?-2:sourceWidth==17?0:12;
        tile->blitter->set_placement(SDL_Rect{x,int(n%3)-1,sourceWidth,5},LayoutFit::stretch,opacity);
        tile->need_crop=true;
        tiles.push_back(std::move(tile));
        const auto frozen=freeze_layers(screen,epoch);
        std::vector<Placement> plans;
        for(const auto &draw:frozen) {
          auto plan=plan_placement(draw,w,h);require(plan.supported(),plan.reason);
          if(control=="source-alpha" && plan.sampling[12]==1)plan.sampling[12]=2;
          if(control=="opacity" && opacity!=255)plan.sampling[14]=255;
          if(control=="tail" && plan.sampling[12]==1)
            plan.sampling[17]=(plan.sampling[17]+3)/4*4; // Disable only byte tails; keep native rounding.
          plans.push_back(plan);
        }
        screen.blit(tiles.back().get());
        if(opacity==127)for(int y=0;y<h;++y)for(int x=w;x<w+3;++x)
          require(padded[y*(w+3)+x]==0x19a7c35e,"CPU padding changed");
        const auto cpu=capture(screen);std::vector<unsigned char> gpu;
        {
          auto &pool=owner.resources(epoch);
          const auto admission=pool.begin(1,w,h,true,frozen,true);require(bool(admission.token),admission.reason);
          require(pool.submit_composite(admission.token,[&](auto *cmd,auto *target,auto *scratch,const auto &sources) {
            renderer.composite(cmd,target,scratch,w,h,plans,sources,{0,252.f/255,175.f/255,128.f/255});
          }),"composite submit");
          require(pool.drain() && pool.read(admission.token,gpu),"fenced validation readback");
          require(pool.release(admission.token),"consumer release");
        }
        require(cpu.size()==gpu.size(),"capture size");unsigned mismatch=0,maxdiff=0,first=0;
        for(unsigned i=0;i<cpu.size();++i)if(cpu[i]!=gpu[i]) {
          if(!mismatch)first=i;++mismatch;maxdiff=std::max(maxdiff,unsigned(std::abs(int(cpu[i])-gpu[i])));
        }
        const auto name=std::to_string(scenarios)+"-"+std::to_string(n);
        cpuFrames.write(reinterpret_cast<const char*>(cpu.data()),cpu.size());
        gpuFrames.write(reinterpret_cast<const char*>(gpu.data()),gpu.size());
        require(bool(cpuFrames) && bool(gpuFrames),"packed captures write");
        cases.emplace_back(Json::Object{{"name",name},{"operation",operation},{"alpha",int(alpha)},{"opacity",int(opacity)},
          {"sourceWidth",sourceWidth},{"layers",int(layers)},{"prefix",int(n+1)},{"mismatches",int(mismatch)},
          {"defaultCopy",defaultCopy},
          {"offset",int(frames*w*h*4)},{"bytes",w*h*4},
          {"maxDifference",int(maxdiff)},{"firstX",int(first/4%w)},{"firstY",int(first/4/w)},{"firstChannel",int(first%4)}});
        if(mismatch)++failures;++frames;
      }
      for(auto &tile:tiles)screen.rem_layer(tile.get());++scenarios;
    }
    }),"native blend batch");
    cpuFrames.close();gpuFrames.close();
    require(bool(cpuFrames) && bool(gpuFrames),"packed captures close");
    // Scratch shares the exact preflight budget and frame retirement lifetime.
    unsigned resourceControls=0;
    Json::Array resourceResults;
    require(owner.operate(epoch,[&](auto *device) {
      auto frame=std::make_shared<freej_engine::Frame>();frame->layout={1,1,4,freej_engine::FrameFormat::rgba32};
      frame->generation=1;frame->source_incarnation=999;frame->pixels={0x7ff70040};
      FrozenDraw draw;draw.frame=frame;draw.image={999,epoch,1,frame->layout};
      {
        ResourceStats stats;stats.limit=16;
        ResourcePool pool(device,epoch,stats,[]{},[]{return true;});
        require(!pool.begin(1,1,1,true,{draw},true).token && stats.allocations==0 && stats.bytes==0,"scratch budget mutated");
        resourceResults.emplace_back(Json::Object{{"case","budget"},{"limit",16},{"allocations",int(stats.allocations)},{"bytes",int(stats.bytes)}});
        const auto token=pool.begin(1,1,1,true,{draw}).token;
        require(bool(token) && pool.cancel(token) && pool.drain(),"non-scratch fit control");
        ++resourceControls;
      }
      ResourceStats stats;stats.limit=128;
      {
        ResourcePool pool(device,epoch,stats,[]{},[]{return true;});
        pool.fail_allocation_after(2);
        const auto failed=pool.begin(1,1,1,true,{draw},true);
        require(!failed.token && std::string(failed.reason)=="scratch-allocation" && stats.inflight==0 && stats.bytes==8,
          "scratch allocation rollback");++resourceControls;
        resourceResults.emplace_back(Json::Object{{"case","allocation-rollback"},{"bytes",int(stats.bytes)},{"inflight",int(stats.inflight)}});
        pool.fail_allocation_after(-1);
        const auto a=pool.begin(1,1,1,true,{draw},true).token;require(bool(a),"scratch retry");
        require(stats.bytes==20,"scratch payload accounting");
        const auto encode=[](auto *cmd,auto *target,auto *scratch,const auto&) {
          require(target!=scratch,"scratch alias");
          SDL_GPUColorTargetInfo color{};color.texture=target;color.load_op=SDL_GPU_LOADOP_CLEAR;color.store_op=SDL_GPU_STOREOP_STORE;
          auto *pass=SDL_BeginGPURenderPass(cmd,&color,1,nullptr);require(pass,"scratch test render");SDL_EndGPURenderPass(pass);
        };
        require(pool.submit_composite(a,encode) && pool.drain() && pool.release(a),"scratch frame retire");
        const auto allocations=stats.allocations;
        const auto b=pool.begin(1,1,1,true,{draw},true).token;
        require(bool(b) && stats.allocations==allocations,"scratch storage not reused");
        require(pool.submit_composite(b,encode) && pool.drain() && pool.release(b),"scratch reused frame retire");
        pool.detach(1);require(stats.bytes==8 && stats.inflight==0,"scratch detach accounting");++resourceControls;
        resourceResults.emplace_back(Json::Object{{"case","reuse-detach"},{"plateauAllocations",int(allocations)},
          {"allocations",int(stats.allocations)},{"bytes",int(stats.bytes)},{"inflight",int(stats.inflight)}});
      }
      require(stats.bytes==0 && stats.allocations==stats.releases,"scratch teardown leak");++resourceControls;
      resourceResults.emplace_back(Json::Object{{"case","teardown"},{"bytes",int(stats.bytes)},
        {"allocations",int(stats.allocations)},{"releases",int(stats.releases)}});
    }),"scratch controls");
    // Unknown operations and undefined legacy float conversions preselect CPU.
    Json::Array admissionResults;
    const auto reject=[&](const FrozenDraw &draw,const char *name,const char *reason) {
      const auto plan=plan_placement(draw,w,h);
      if(plan.supported() || std::string(plan.reason)!=reason)
        throw std::runtime_error(std::string(name)+": expected "+reason+", got "+plan.reason);
      admissionResults.emplace_back(Json::Object{{"name",name},{"reason",plan.reason}});
    };
    FrozenDraw rejected;rejected.geometry.init(3,3,32);rejected.blit_name="XOR";rejected.blit_type=Blit::LINEAR;
    reject(rejected,"linear-operation","unsupported-operation");
    rejected.blit_name="SDL";rejected.blit_type=Blit::LINEAR;
    reject(rejected,"disguised-linear-operation","unsupported-operation");
    rejected.blit_name="ALPHA";rejected.blit_type=Blit::SDL;
    reject(rejected,"missing-alpha","alpha-parameter");
    FrozenParameter parameter;parameter.type=Parameter::NUMBER;parameter.value.resize(sizeof(double));
    float invalid=std::numeric_limits<float>::quiet_NaN();std::memcpy(parameter.value.data(),&invalid,sizeof(invalid));
    rejected.parameters.push_back(parameter);reject(rejected,"undefined-alpha","alpha-conversion");
    std::ofstream out(output/"results.json");out<<Json(Json::Object{{"cases",cases},{"frames",int(frames)},
      {"scenarios",int(scenarios)},{"mismatchedFrames",int(failures)},{"profile",blend_profile()},
      {"device",deviceInfo},{"controls",int(admissionResults.size())},{"admission",admissionResults},
      {"resourceControls",int(resourceControls)},{"resources",resourceResults}}).dump()<<'\n';
    require(bool(out),"summary write");owner.retire();
    std::cout<<"frames="<<frames<<" mismatched="<<failures<<" profile="<<blend_profile()<<'\n';return 0;
  }catch(const std::exception &error){std::cerr<<error.what()<<" ("<<SDL_GetError()<<")\n";return 1;}
}
