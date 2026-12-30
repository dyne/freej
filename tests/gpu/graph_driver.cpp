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
void frozen_upload_controls(freej_gpu::ResourcePool &pool,std::uint64_t epoch) {
  using namespace freej_gpu;
  constexpr std::uint64_t output=9002;
  const auto baseline=pool.uploads();
  const auto base_bytes=pool.stats().bytes;
  const freej_engine::FrameLayout layout{8,8,32,freej_engine::FrameFormat::bgra32};
  std::array<std::uint32_t,64> pixels{};
  freej_engine::FrameStore first,second;
  const auto prepare=[&](const freej_engine::FrameStore &source,bool upload,unsigned pairs) {
    FrozenDraw draw;draw.frame=source.acquire();
    require(bool(draw.frame),"frozen upload source publication");
    draw.image={draw.frame->source_incarnation,epoch,draw.frame->generation,draw.frame->layout};
    const auto uploads=pool.uploads().upload_record.calls;
    require(pool.prepare_graph_uploads(output,{draw},0,0),"prepare frozen graph upload");
    pool.release_graph_uploads(output);
    require(pool.drain(),"settle frozen graph upload");
    const auto &counters=pool.uploads();
    require(counters.upload_record.calls==uploads+unsigned(upload),"frozen graph upload cache hit");
    require(counters.texture_allocations==baseline.texture_allocations+pairs &&
      counters.transfer_allocations==baseline.transfer_allocations+pairs &&
      pool.stats().bytes==base_bytes+pairs*pixels.size()*8,"frozen graph upload allocations");
  };
  first.publish(first.prepare(pixels.data(),layout));
  prepare(first,true,1);
  second.publish(second.prepare(pixels.data(),layout));
  prepare(second,true,2);
  for(unsigned revision=1;revision<=8;++revision) {
    pixels[0]=revision;
    first.publish(first.prepare(pixels.data(),layout));
    prepare(first,true,2);
    prepare(first,false,2);
    prepare(second,false,2);
  }
  std::cout<<"Frozen graph uploads retained two texture/staging pairs across eight revisions\n";
}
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
    require(pool.release(child),"release graph child");require(pool.drain(),"drain graph arena");

    pool.hold_output_for_test(output,true);
    auto reusable=make(),consumer=make();clear(reusable,{1,0,0,1});
    GraphTextureInput parent;parent.resident=reusable;
    require(pool.submit_graph(consumer,{parent,parent},[&](auto *command,auto *target,auto*,const auto &sources){
      require(sources.size()==2 && sources[0]==sources[1],"reused target repeated edges");
      auto *copy=SDL_BeginGPUCopyPass(command);require(copy,"reuse consumer copy");
      const SDL_GPUTextureLocation from{sources[0],0,0,0,0,0},to{target,0,0,0,0,0};
      SDL_CopyGPUTextureToTexture(copy,&from,&to,8,8,1,false);SDL_EndGPUCopyPass(copy);
    }),"reuse consumer submission");
    const auto allocations=pool.stats().allocations;
    require(!pool.renew_graph(reusable),"held consumer must prevent graph reuse");
    pool.hold_output_for_test(output,false);
    const auto renewed=pool.renew_graph(reusable);
    require(renewed && renewed.serial!=reusable.serial && !pool.release(reusable),"renewed target requires a fresh token");
    require(pool.stats().allocations==allocations,"renewal must keep its physical texture");
    clear(renewed,{0,0,1,1});
    require(pool.materialize(consumer,data) && data.size()==256,"previous consumer observation");
    for(unsigned i=0;i<64;++i)require(data[i*4]==255 && data[i*4+1]==0 && data[i*4+2]==0 && data[i*4+3]==255,"previous consumer saw new target contents");
    require(pool.release(renewed)&&pool.release(consumer),"release renewed and consumed targets");
    require(pool.drain(),"drain reused graph arena");pool.detach(output);pool.poll();
    require(pool.stats().inflight==0 && pool.stats().bytes==0,"all repeated parent pins and reservations retired");
  });
  const auto epoch=owner.generation();
  owner.operate(epoch,[&](auto*) {
    auto &pool=owner.resources(epoch);
    frozen_upload_controls(pool,epoch);
    std::array<std::uint32_t,64> pixels{};
    freej_engine::FrameStore source;
    source.publish(source.prepare(pixels.data(),{8,8,32,freej_engine::FrameFormat::bgra32}));
    FrozenDraw draw;draw.frame=source.acquire();
    require(bool(draw.frame),"immutable source lease");
    draw.image={draw.frame->source_incarnation,epoch,draw.frame->generation,draw.frame->layout};
    constexpr std::uint64_t output=9002;
    require(pool.prepare_graph_uploads(output,{draw},0,0),"preflight immutable source");
    auto reservation=pool.begin(output,8,8,false,{});
    require(bool(reservation.token),"graph loss reservation");
    GraphTextureInput input;input.prepared=1;
    pool.fail_submit_for_test();
    require(!pool.submit_graph(reservation.token,{input},[](auto*,auto*,auto*,const auto&){})
      && owner.state()==DeviceState::retiring,"device loss with a pinned graph upload");
  });
  require(owner.state()==DeviceState::failed && owner.resource_stats().bytes==0,"owner must retire graph uploads before the device");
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
  require(frame==freej_gpu::capture_live(*screen),"repeat observation of committed revision must share its immutable lease");
  const auto resources=freej_gpu::live_resources_for_test(*screen,true);
  if(resources.inflight!=1)throw std::runtime_error("graph leaked an intermediate parent pin");
  std::ofstream out(argv[2],std::ios::binary);
  out.write(reinterpret_cast<const char*>(frame->pixels.data()),frame->pixels.size()*4);
  if(!out)throw std::runtime_error("graph capture write");
  return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
