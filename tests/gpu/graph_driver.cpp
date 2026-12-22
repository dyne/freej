#include "gpu/live.h"
#include "gpu/resources.h"
#include <context.h>
#include <jsparser.h>
#include <screen.h>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <thread>
namespace {
void require(bool ok,const char *why){if(!ok)throw std::runtime_error(why);}
void resource_controls() {
  using namespace freej_gpu;
  DeviceOwner owner;owner.start(Mode::vulkan);require(owner.state()==DeviceState::ready,"graph resource owner");
  owner.operate(owner.generation(),[&](auto*){
    auto &pool=owner.resources(owner.generation());pool.hold_completions(true);
    const std::uint64_t output=9001;
    auto make=[&]{auto result=pool.begin(output,8,8,false,{},false,8);require(bool(result.token),"graph arena admission");return result.token;};
    auto clear=[&](FrameToken token,SDL_FColor rgba){require(pool.submit_graph(token,{},[&](auto *command,auto *target,auto*,const auto&){
      SDL_GPUColorTargetInfo color{};color.texture=target;color.load_op=SDL_GPU_LOADOP_CLEAR;color.store_op=SDL_GPU_STOREOP_STORE;color.clear_color=rgba;
      auto *pass=SDL_BeginGPURenderPass(command,&color,1,nullptr);require(pass,"graph clear");SDL_EndGPURenderPass(pass);
    }),"graph clear submission");};
    auto first=make(),second=make();clear(first,{1,0,0,1});clear(second,{0,0,1,1});
    auto child=make();GraphTextureInput a,b;a.resident=first;b.resident=second;
    require(pool.submit_graph(child,{a,a,b},[&](auto *command,auto *target,auto*,const auto &sources){
      require(sources.size()==3 && sources[0]==sources[1] && sources[0]!=sources[2],"ordered repeated parents");
      auto *copy=SDL_BeginGPUCopyPass(command);require(copy,"parent copy");
      const SDL_GPUTextureLocation from{sources[0],0,0,0,0,0},to{target,0,0,0,0,0};
      SDL_CopyGPUTextureToTexture(copy,&from,&to,8,8,1,false);SDL_EndGPUCopyPass(copy);
    }),"parent submission");
    auto rollback=make();auto foreign=a;++foreign.resident.epoch;
    require(!pool.submit_graph(rollback,{a,foreign},[](auto*,auto*,auto*,const auto&){}),"partial parent validation rollback");
    require(pool.release(first)&&pool.release(second),"release held parents");
    auto invalid=make();require(!pool.submit_graph(invalid,{a},[](auto*,auto*,auto*,const auto&){}),"released parent rejection");
    std::vector<unsigned char> data;
    require(!pool.materialize(child,data),"held completion must not expose pixels");
    require(pool.stats().inflight==3,"held parents cannot recycle");
    std::vector<FrameToken> reservations;for(unsigned i=0;i<5;++i)reservations.push_back(make());
    require(!pool.begin(output,8,8,false,{},false,8).token,"bounded graph slots");
    for(auto token:reservations)require(pool.cancel(token),"cancel graph reservation");
    pool.hold_completions(false);pool.poll();
    require(pool.materialize(child,data)&&data.size()==256,"graph explicit observation");
    for(unsigned i=0;i<64;++i)require(data[i*4]==255 && data[i*4+1]==0 && data[i*4+2]==0 && data[i*4+3]==255,"resident parent pixels");
    require(pool.release(child),"release graph child");require(pool.drain(),"drain graph arena");pool.detach(output);pool.poll();
    require(pool.stats().inflight==0 && pool.stats().bytes==0,"all repeated parent pins and reservations retired");
  });
  owner.retire();
}
}
int main(int argc,char **argv)try {
  if(argc!=4)throw std::runtime_error("expected graph script, capture, normal|late");
  freej_gpu::enable_live();
  resource_controls();
  Context context;
  auto *screen=context.script_screen("sdl");
  if(!screen || !screen->init(32,16,32) || !context.add_screen(screen))throw std::runtime_error("graph viewport");
  bool locked=std::string(argv[3])=="guard";
  if(locked)require(screen->lock(),"lock graph validation surface");
  struct Unlock {ViewPort *screen;bool &locked;~Unlock(){if(locked)screen->unlock();}} unlock{screen,locked};
  if(std::string(argv[3])=="late")freej_gpu::fault_live_for_test(*screen,freej_gpu::LiveFault::graph_submit);
  ShowId show=0;
  if(std::string(argv[3])=="worker") {std::thread worker([&]{show=context.js->open_show(argv[1]);});worker.join();}
  else show=context.js->open_show(argv[1]);
  if(locked){screen->unlock();locked=false;}
  if(!show || !context.quit || freej_gpu::live_failed())throw std::runtime_error("graph show failed");
  screen->show();
  // Separate validation pass: capture the committed offscreen texture, never
  // the swapchain. Graph render trace was recorded before this explicit read.
  auto frame=freej_gpu::capture_live(*screen);
  if(!frame || frame->pixels.size()!=512)throw std::runtime_error("graph target readback");
  const auto resources=freej_gpu::live_resources_for_test(*screen,true);
  if(resources.inflight!=1)throw std::runtime_error("graph leaked an intermediate parent pin");
  std::ofstream out(argv[2],std::ios::binary);
  out.write(reinterpret_cast<const char*>(frame->pixels.data()),frame->pixels.size()*4);
  if(!out)throw std::runtime_error("graph capture write");
  return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
