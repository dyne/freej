#include "gpu/device_owner.h"
#include "gpu/resources.h"
#include "gpu/placement.h"
#include "gpu/history.h"
#include "replay_fixture.h"
#include <blitter.h>
#include <sdl_screen.h>
#include <mixer.h>
#include <fastmemcpy.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
using namespace freej_gpu;
using freej_gpu_test::require;
using freej_edit::Json;
struct Tile:freej_gpu_test::Tile {using freej_gpu_test::Tile::Tile;using Layer::publish_frame;};
void custom(void*,void*,int,Linklist<Parameter>*) {}
std::vector<unsigned char> capture(SdlScreen &screen,int w,int h) {
  std::vector<unsigned char> bytes;
  for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
    auto word=static_cast<const std::uint32_t*>(screen.get_surface())[y*(screen.sdl_screen->pitch/4)+x];
    for(int shift:{16,8,0,24})bytes.push_back(word>>shift);
  }return bytes;
}
int main(int argc,char **argv) {
  if(argc!=3)return 2;
  try {
    std::filesystem::path out(argv[1]);std::filesystem::create_directories(out);
    const std::string control=argv[2];find_best_memcpy();
    DeviceOwner owner;auto observed=owner.start(Mode::vulkan);
    if(owner.state()!=DeviceState::ready)return observed.state==ProbeState::no_device || observed.state==ProbeState::missing_loader?77:1;
    Json::Array cases,rejections,copyControls;unsigned frames=0,failed=0;Json deviceInfo;
    std::ofstream cpuFile(out/"frames.cpu",std::ios::binary),gpuFile(out/"frames.rgba",std::ios::binary);
    require(owner.operate(observed.generation,[&](auto *device) {
      auto props=SDL_GetGPUDeviceProperties(device);
      deviceInfo=Json::Object{{"driver",SDL_GetGPUDeviceDriver(device)},
        {"device",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_NAME_STRING,"unknown")}};
      PlacementRenderer renderer(device);
      for(const char *mode:{"ADD","SUB","MEAN","ABSDIFF","MULT","REDMASK"})
      for(unsigned threshold:{0,1,127,128,254,255})for(unsigned opacity:{0,1,127,128,254,255})
      for(bool exhaustive:{true,false}) {
        if(std::string(mode)!="REDMASK" && threshold!=0)continue;
        if(exhaustive && opacity!=255)continue;
        const int w=exhaustive?256:17,h=exhaustive?256:7,sw=exhaustive?w:19,sh=exhaustive?h:9;
        const int x=exhaustive?0:opacity==128?-4:-2, y=exhaustive?0:opacity==128?1:-1;
        SdlScreen screen(true);require(screen.init(w,h,32),"CPU screen");
        Tile tile(1,sw,sh,false);require(screen.add_layer(&tile),"attach linear layer");
        for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
          std::uint32_t word=0;int channel=0;
          for(int shift:{16,8,0,24})word|=std::uint32_t((y+channel++*61)&255)<<shift;
          static_cast<std::uint32_t*>(screen.get_surface())[y*(screen.sdl_screen->pitch/4)+x]=word;
        }
        freej_engine::FrameStore background;
        background.publish(background.prepare(screen.get_surface(),{w,h,screen.sdl_screen->pitch,freej_engine::FrameFormat::rgba32}));
        FrozenDraw base;base.frame=background.acquire();base.image={base.frame->source_incarnation,observed.generation,base.frame->generation,base.frame->layout};
        for(int y=0;y<sh;++y)for(int x=0;x<sw;++x) {
          std::uint32_t word=0;int channel=0;
          for(int shift:{16,8,0,24})word|=std::uint32_t((x+channel++*37+y*(exhaustive?0:71))&255)<<shift;
          tile.input[y*(tile.input_stride/4)+x]=word;
        }
        tile.geo.bytewidth=tile.input_stride;tile.publish_frame(tile.input.data());
        tile.geo.bytewidth=freej_engine::FrameAccess::layer(tile)->layout.stride_bytes;
        require(tile.set_blit(mode),"select production linear mode");
        if(std::string(mode)=="REDMASK") {float live=threshold;std::memcpy(tile.current_blit->parameters.begin()->value,&live,sizeof(live));}
        tile.blitter->set_placement(SDL_Rect{x,y,sw,sh},LayoutFit::stretch,opacity);tile.need_crop=true;
        auto frozen=freeze_layers(screen,observed.generation,true);require(frozen.size()==1,"frozen input count");
        auto plan=plan_placement(frozen[0],w,h);require(plan.supported(),plan.reason);
        if(frames==0) {
          auto linear=frozen[0];linear.placement.opacity=255;require(tile.set_blit("SDL"),"copy control mode");
          auto copy=freeze_layers(screen,observed.generation,true)[0];
          copy.placement.opacity=255;
          // A fresh copy-only canvas must fit without reserving a scratch target.
          HistoryCanvas canvas(owner,900,[](const char*){});
          CanvasInput input;input.width=w;input.height=h;input.clear=true;input.draws={copy,copy};
          std::vector<unsigned char> previousPixels;
          std::uint64_t previousCopyBytes=0;
          const auto compare=[&](const char *name,bool legacyControl=false) {
            if(input.clear)screen.clear();
            for(const auto &draw:input.draws) {
              require(tile.set_blit(draw.blit_name.c_str()),"copy control CPU mode");
              const auto &p=draw.placement;
              tile.blitter->set_placement(SDL_Rect{p.x,p.y,p.width,p.height},LayoutFit::stretch,p.opacity);tile.need_crop=true;
              screen.blit(&tile);
            }
            auto expected=capture(screen,w,h),actual=std::vector<unsigned char>{};
            auto pixels=canvas.capture();require(bool(pixels),"copy control readback");
            for(auto word:pixels->pixels)for(int shift:{16,8,0,24})actual.push_back(word>>shift);
            require(actual==expected,"copy routing pixel mismatch");
            unsigned discriminating=0;
            if(legacyControl) {
              for(int y=0;y<h;++y)for(int x=0;x<8;++x)for(int c=0;c<3;++c) {
                const auto i=(y*w+x)*4+c;
                if(expected[i]!=(input.clear?previousPixels[i]:0))++discriminating;
              }
              require(discriminating>0,"copy control obscured blend/history");
            }
            previousPixels=expected;
            const auto copyBytes=canvas.costs().canvas_copy_bytes-previousCopyBytes;
            previousCopyBytes=canvas.costs().canvas_copy_bytes;
            copyControls.emplace_back(Json::Object{{"case",name},{"copyBytes",std::int64_t(copyBytes)},
              {"copyCommands",std::int64_t(copyBytes/(std::uint64_t(w)*h*4))},
              {"draws",std::int64_t(canvas.costs().gpu_draws)},{"mismatches",0},{"discriminatingBytes",int(discriminating)}});
            owner.operate(observed.generation,[&](auto*){require(owner.resources(observed.generation).drain(),"copy control drain");});
          };
          const auto before=owner.resource_stats();require(canvas.begin(input) && canvas.submit(),"copy-only history submit");
          require(canvas.costs().canvas_copy_bytes==0,"copy-only frame recorded redundant copies");
          const auto first=owner.resource_stats();
          require(first.allocations==before.allocations+3,"copy-only frame allocated scratch");
          compare("copy-only");
          auto partial=copy;partial.placement.x=8;
          input.draws={copy,linear,partial};require(canvas.begin(input) && canvas.submit(),"mixed history submit");
          compare("mixed",true);
          partial.placement.x=12;input.draws={partial};input.clear=false;require(canvas.begin(input) && canvas.submit(),"no-clear copy-only submit");
          compare("retained-copy-only",true);
          auto edge=linear;
          edge.placement.x=1; // One column of retained pixels must survive.
          input.draws={edge,linear};
          require(canvas.begin(input) && canvas.submit(),"even destination reads submit");
          compare("retained-edge-even");
          auto clipped=copy;
          clipped.placement.x=-1;
          input.clear=true;input.draws={clipped,linear,linear,linear};
          require(canvas.begin(input) && canvas.submit(),"odd destination reads submit");
          compare("clear-clipped-odd");
          require(first.submitted==before.submitted+1,"copy-only submission count");
          canvas.close();require(tile.set_blit(mode),"restore linear control mode");
          tile.blitter->set_placement(SDL_Rect{-2,-1,sw,sh},LayoutFit::stretch,opacity);tile.need_crop=true;
          for(int y=0;y<h;++y)std::memcpy(static_cast<char*>(screen.get_surface())+y*screen.sdl_screen->pitch,
            base.frame->pixels.data()+y*w,w*4);
        }
        // All controls alter one semantic choice while retaining GPU execution.
        if(control=="mean" && std::string(mode)=="MEAN")plan.sampling[12]=4;
        if(control=="sub" && std::string(mode)=="SUB")plan.sampling[12]=6;
        if(control=="mult" && std::string(mode)=="MULT")plan.sampling[12]=3;
        if(control=="mask" && std::string(mode)=="REDMASK")plan.sampling[13]=threshold==255?254:threshold+1;
        if(control=="alpha")plan.sampling[14]=255-opacity;
        screen.blit(&tile);auto cpu=capture(screen,w,h);std::vector<unsigned char> gpu;
        auto &pool=owner.resources(observed.generation);
        auto admission=pool.begin(1,w,h,true,{base,frozen[0]},true);require(bool(admission.token),admission.reason);
        require(pool.submit_composite(admission.token,[&](auto *cmd,auto *target,auto *scratch,const auto &sources) {
          renderer.composite(cmd,target,scratch,w,h,{Placement{},plan},sources,{0,0,0,0},sources[0]);
        }),"linear GPU submit");
        require(pool.drain() && pool.read(admission.token,gpu),"linear readback");require(pool.release(admission.token),"linear release");pool.detach(1);
        require(cpu.size()==gpu.size(),"capture sizes");unsigned mismatch=0,maximum=0,first=0;
        for(unsigned i=0;i<cpu.size();++i)if(cpu[i]!=gpu[i]) {if(!mismatch)first=i;++mismatch;maximum=std::max(maximum,unsigned(std::abs(int(cpu[i])-gpu[i])));}
        auto offset=cpuFile.tellp();cpuFile.write(reinterpret_cast<char*>(cpu.data()),cpu.size());gpuFile.write(reinterpret_cast<char*>(gpu.data()),gpu.size());
        cases.emplace_back(Json::Object{{"mode",mode},{"threshold",int(threshold)},{"opacity",int(opacity)},{"exhaustive",exhaustive},
          {"width",w},{"height",h},{"originX",x},{"originY",y},{"sourceWidth",sw},{"sourceHeight",sh},
          {"offset",int(offset)},{"bytes",int(cpu.size())},{"mismatches",int(mismatch)},
          {"maximum",int(maximum)},{"firstX",int(first/4%w)},{"firstY",int(first/4/w)},{"firstChannel",int(first%4)}});
        ++frames;if(mismatch)++failed;
        const auto reject=[&](FrozenDraw draw,const char *label,const char *reason) {
          const auto before=pool.stats();
          auto rejected=plan_placement(draw,w,h);require(!rejected.supported() && std::string(rejected.reason)==reason,label);
          const auto after=pool.stats();require(before.allocations==after.allocations && before.submitted==after.submitted && before.bytes==after.bytes,
            "rejection changed GPU resources");
          rejections.emplace_back(Json::Object{{"case",label},{"reason",rejected.reason}});
        };
        auto changed=frozen[0];changed.cpu_fun=custom;reject(changed,"custom callback","unqualified-linear-callback");
        changed=frozen[0];changed.blit_name="XOR";reject(changed,"unsupported mode","unsupported-operation");
        if(frames==1) {
          for(const char *name:{"RGB","MULTNOR","DIV","MULTDIV2","MULTDIV4","AND","OR","XOR","RED","GREEN","BLUE",
              "GREENMASK","BLUEMASK","NEG","ADDB","ADDBH","SUBB","SHL","SHLB","SHR","MULB","BIN"}) {
            changed=frozen[0];changed.blit_name=name;reject(changed,name,"unsupported-operation");
          }
          changed=frozen[0];changed.blit_type=Blit::PAST;reject(changed,"history callback","unsupported-operation");
        }
        if(std::string(mode)=="REDMASK") {
          changed=frozen[0];changed.parameters.clear();reject(changed,"missing mask parameter","linear-parameter");
          for(float bad:{-1.f,256.f,std::numeric_limits<float>::quiet_NaN(),std::numeric_limits<float>::infinity()}) {
            changed=frozen[0];std::memcpy(changed.parameters[0].value.data(),&bad,sizeof(bad));reject(changed,"undefined mask conversion","linear-conversion");
          }
        }
        screen.rem_layer(&tile);
      }
    }),"linear native operation");
    cpuFile.close();gpuFile.close();require(bool(cpuFile)&&bool(gpuFile),"write captures");
    std::ofstream summary(out/"results.json");summary<<Json(Json::Object{{"frames",int(frames)},{"mismatchedFrames",int(failed)},
      {"cases",cases},{"rejections",rejections},{"copyControls",copyControls},{"device",deviceInfo}}).dump()<<'\n';require(bool(summary),"write summary");
    owner.retire();std::cout<<"frames="<<frames<<" failed="<<failed<<'\n';return 0;
  }catch(const std::exception &e){std::cerr<<e.what()<<" ("<<SDL_GetError()<<")\n";return 1;}
}
