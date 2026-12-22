#include "gpu/device_owner.h"
#include "gpu/resources.h"
#include "gpu/placement.h"
#include "replay_fixture.h"
#include <blitter.h>
#include <sdl_screen.h>
#include <fastmemcpy.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cmath>
#include <limits>

using namespace freej_gpu;
using freej_gpu_test::require;
using freej_gpu_test::Tile;
using freej_edit::Json;
namespace {
constexpr int width=31,height=23;
struct PlacementTile : Tile { using Tile::Tile; using Layer::publish_frame; };
struct Case {
  const char *name; int w,h,x,y; double zx=1,zy=1,angle=0;
  bool zoom=false,rotate=false,aa=false,box=false;
  SDL_Rect destination{};LayoutFit fit=LayoutFit::contain;
  const char *fallback=nullptr;
};
void save(const std::filesystem::path &path,const std::vector<unsigned char> &bytes) {
  std::ofstream out(path,std::ios::binary);out.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());require(bool(out),"capture write");
}
}
int main(int argc,char **argv) {
  if(argc!=3)return 2;
  try {
    const std::filesystem::path output(argv[1]);std::filesystem::create_directories(output);
    const bool perturb=std::string(argv[2])=="shift";
    find_best_memcpy();
    DeviceOwner owner;const auto observation=owner.start(Mode::vulkan);
    if(owner.state()!=DeviceState::ready) return observation.state==ProbeState::no_device || observation.state==ProbeState::missing_loader?77:1;
    const auto epoch=observation.generation;
    Json deviceInfo;
    require(owner.operate(epoch,[&](auto *device) {
      const auto props=SDL_GetGPUDeviceProperties(device);
      deviceInfo=Json::Object{{"driver",SDL_GetGPUDeviceDriver(device)},
        {"device",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_NAME_STRING,"unknown")},
        {"driverName",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING,"unknown")},
        {"driverVersion",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING,"unknown")}};
    }),"device identity");
    const Case cases[]={
      {"odd-corners",7,5,3,4}, {"recovered-hidden",7,5,3,4}, {"one-pixel",1,1,30,22},
      {"border-row",9,1,-1,22}, {"border-column",1,9,30,-1},
      {"negative",7,5,-3,-2}, {"right-bottom",7,5,29,21}, {"offscreen",7,5,-20,2},
      {"zoom-integer",7,5,4,4,2,2,0,true},
      {"zoom-fractional",7,5,4,4,1.6,0.8,0,true},
      {"zoom-down",7,5,4,4,0.6,0.6,0,true},
      {"zoom-flip",7,5,4,4,-1.6,1.4,0,true},
      {"rotate90",7,5,4,4,1,1,90,false,true},
      {"rotate37",7,5,4,4,1,1,37,false,true},
      {"rotate37-clipped",7,5,-2,-1,1.6,0.5,37,true,true},
      {"rotate-negative",7,5,3,4,-1,1,-37,false,true},
      {"angle-zero",7,5,3,4,1.6,0.5,0,false,true},
      {"contain-exact",7,5,0,0,1,1,0,false,false,false,true,{2,3,7,9},LayoutFit::contain},
      {"transform-layout",7,5,0,0,2,2,0,true,false,false,true,{-2,3,14,10},LayoutFit::stretch},
      {"contain-resized",7,5,0,0,1,1,0,false,false,false,true,{2,3,14,18},LayoutFit::contain,"filtered-layout"},
      {"cover-resized",7,5,0,0,1,1,0,false,false,false,true,{2,3,10,10},LayoutFit::cover,"filtered-layout"},
      {"antialias-zoom",7,5,3,4,1.6,1.4,0,true,false,true,false,{},LayoutFit::contain,"filtered-transform"},
      {"antialias-rotation",7,5,3,4,1,1,37,false,true,true,false,{},LayoutFit::contain,"filtered-transform"},
      {"zero-layout",7,5,0,0,1,1,0,false,false,false,true,{0,0,0,4},LayoutFit::contain}
    };
    Json::Array results;unsigned frames=0,texturedDraws=0,fallbacks=0;
    for (const auto &test:cases) {
      SdlScreen screen(true);require(screen.init(width,height,32),"CPU viewport");
      PlacementTile tile(1,test.w,test.h,false);require(screen.add_layer(&tile),"attach CPU layer");
      tile.publish(0);
      // Labeled borders and distinct corners, with hidden RGB and alpha edges.
      for (int y=0;y<test.h;++y) for(int x=0;x<test.w;++x)
        tile.input[y*(tile.input_stride/4)+x]=((x+y)%2?0x00000000u:0x7f000000u)|
          ((x==0?239:x==test.w-1?71:31)<<16)|((y==0?211:y==test.h-1?61:17)<<8)|(x*23+y*7);
      // Publish through the real immutable frame path again, without pattern regeneration.
      tile.geo.bytewidth=tile.input_stride;tile.publish_frame(tile.input.data());
      tile.geo.bytewidth=freej_engine::FrameAccess::layer(tile)->layout.stride_bytes;
      tile.geo.x=test.x;tile.geo.y=test.y;tile.zoom_x=test.zx;tile.zoom_y=test.zy;
      tile.zooming=test.zoom;tile.rotating=test.rotate;tile.rotate=test.angle;tile.antialias=test.aa;tile.need_crop=true;
      require(tile.set_blit("SDL"),"copy operation");
      if(test.box)tile.blitter->set_placement(test.destination,test.fit,255);
      if(std::string(test.name)=="recovered-hidden") {
        tile.geo.x=-20;screen.blit(&tile);require(tile.hidden,"offscreen CPU crop precondition");
        tile.geo.x=test.x;tile.need_crop=true;
      }
      auto frozen=freeze_layers(screen,epoch);require(frozen.size()==1,"freeze before CPU mutation");
      if(std::string(test.name)=="recovered-hidden")require(frozen[0].hidden,"stale hidden snapshot precondition");
      auto plan=plan_placement(frozen[0],width,height);
      screen.clear();screen.blit(&tile);
      std::vector<unsigned char> cpu;
      const auto *pixels=static_cast<const std::uint32_t*>(screen.get_surface());
      for(int y=0;y<height;++y)for(int x=0;x<width;++x) {
        const auto word=pixels[y*(screen.sdl_screen->pitch/4)+x];
        cpu.insert(cpu.end(),{static_cast<unsigned char>(word>>16),static_cast<unsigned char>(word>>8),
          static_cast<unsigned char>(word),static_cast<unsigned char>(word>>24)});
      }
      save(output/(std::string(test.name)+".cpu"),cpu);
      if (test.fallback) {
        require(!plan.supported() && std::string(plan.reason)==test.fallback,"unsupported sampling admitted");++fallbacks;
        results.emplace_back(Json::Object{{"name",test.name},{"cpuReason",plan.reason}});
      } else {
        require(plan.supported(),plan.reason);
        if(perturb)plan.sampling[0]+=1;
        std::vector<unsigned char> gpu;
        require(owner.operate(epoch,[&](auto *device) {
          PlacementRenderer renderer(device);auto &pool=owner.resources(epoch);
          const auto admission=pool.begin(1,width,height,true,frozen);require(bool(admission.token),admission.reason);
          require(pool.submit(admission.token,[&](auto *command,auto *target,const auto &textures) {
            renderer.encode(command,target,width,height,{plan},textures);
          }),"textured draw submission");
          require(pool.drain() && pool.read(admission.token,gpu),"draw fence and validation readback");
          require(pool.release(admission.token),"draw consumer release");
        }),"native draw operation");
        save(output/(std::string(test.name)+".rgba"),gpu);
        unsigned mismatches=0,maxdiff=0,first=0;
        require(gpu.size()==cpu.size(),"capture size");
        for(unsigned i=0;i<gpu.size();++i) if(gpu[i]!=cpu[i]) {
          if(!mismatches)first=i;++mismatches;maxdiff=std::max(maxdiff,unsigned(std::abs(int(gpu[i])-cpu[i])));
        }
        results.emplace_back(Json::Object{{"name",test.name},{"mismatches",int(mismatches)},
          {"maxDifference",int(maxdiff)},{"firstX",int(first/4%width)},{"firstY",int(first/4/width)},
          {"firstChannel",int(first%4)},{"empty",plan.empty()}});
        if(mismatches && !perturb)std::cerr<<test.name<<" mismatch="<<mismatches<<" first="<<first<<"\n";
        ++frames;if(!plan.empty())++texturedDraws;
      }
      screen.rem_layer(&tile);
    }
    // Admission controls never call the driver, allocate pixels or mutate CPU state.
    FrozenDraw invalid;invalid.geometry.init(7,5,32);invalid.blit_name="SDL";invalid.blit_type=Blit::SDL;
    invalid.zooming=true;invalid.zoom_x=invalid.zoom_y=1;
    Json::Array admissionResults;
    unsigned controls=0;
    const auto check=[&](const char *name,const Placement &plan,const char *reason,bool empty=false) {
      if(std::string(plan.reason)!=reason)throw std::runtime_error(std::string(name)+": expected "+reason+", got "+plan.reason);
      require(plan.supported()==(std::string(reason)=="none") && plan.empty()==empty,"admission result");
      admissionResults.emplace_back(Json::Object{{"name",name},{"reason",plan.reason},{"supported",plan.supported()},{"empty",plan.empty()}});
      ++controls;
    };
    check("valid-transform",plan_placement(invalid,width,height),"none");
    for(double value:{std::numeric_limits<double>::quiet_NaN(),std::numeric_limits<double>::infinity(),0.,1.e300,1.e-300}) {
      invalid.zoom_x=value;
      const auto expected=std::isfinite(value)?"transform-range":"nonfinite-transform";
      check("invalid-zoom",plan_placement(invalid,width,height),expected,true);
    }
    invalid.zoom_x=invalid.zoom_y=1;invalid.zooming=false;invalid.rotating=true;invalid.angle=std::numeric_limits<double>::quiet_NaN();
    check("invalid-angle",plan_placement(invalid,width,height),"nonfinite-transform",true);
    invalid.rotating=false;invalid.geometry.init(0,5,32);
    check("zero-source",plan_placement(invalid,width,height),"none",true);
    invalid.geometry.init(7,5,32);
    check("zero-output",plan_placement(invalid,0,height),"output-extent",true);
    std::ofstream out(output/"results.json");out<<Json(Json::Object{{"cases",results},{"frames",int(frames)},
      {"texturedDraws",int(texturedDraws)},
      {"fallbacks",int(fallbacks)},{"controls",int(controls)},{"admission",admissionResults},{"device",deviceInfo}}).dump()<<'\n';
    // The device identity is recorded by the runtime wrapper; no physical GPU claim.
    require(bool(out),"results write");owner.retire();
    std::cout<<"gpu-placement: "<<frames<<" frames, "<<texturedDraws<<" textured draws, "<<fallbacks<<" CPU selections, "<<controls<<" admission controls\n";
    return 0;
  } catch(const std::exception &error) {std::cerr<<error.what()<<" ("<<SDL_GetError()<<")\n";return 1;}
}
