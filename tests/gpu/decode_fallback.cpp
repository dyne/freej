#include "gpu/replay.h"
#include "engine/plane_access.h"
#include "replay_fixture.h"
#include <soft_screen.h>
#include <fastmemcpy.h>
#include <new>
#include <cstdlib>
#include <iostream>
namespace {
constexpr unsigned width=34,height=22,bytes=width*height*4;
thread_local void *allocations[2048]{};
thread_local unsigned active=0,peak=0,total=0;
thread_local bool watching=false;
void deallocate(void *pointer) {
  if(watching)for(unsigned i=0;i<active;++i)if(allocations[i]==pointer){allocations[i]=allocations[--active];break;}
  std::free(pointer);
}
void check(bool value,const char *label){if(!value)throw std::runtime_error(label);}
}
void *operator new(std::size_t count) {
  auto *pointer=std::malloc(count?count:1);if(!pointer)throw std::bad_alloc();
  if(watching && count==bytes) {
    if(active==2048)std::abort();
    allocations[active++]=pointer;++total;peak=std::max(peak,active);
  }
  return pointer;
}
void operator delete(void *pointer)noexcept{deallocate(pointer);}
void operator delete(void *pointer,std::size_t)noexcept{deallocate(pointer);}
int main()try {
  find_best_memcpy();
  SoftScreen screen;check(screen.init(width,height,32),"screen");
  freej_gpu_test::Tile tile(1,width,height,true);
  check(screen.add_layer(&tile),"attach");tile.publish(0);
  auto publication=freej_engine::FrameAccess::raw_layer(tile);
  // Fixture construction before any reader/worker sees this generation.
  auto fixture=std::const_pointer_cast<freej_engine::Frame>(publication);
  auto planes=std::make_shared<freej_media::Nv12>();
  planes->width=width;planes->height=height;
  planes->y.assign(width*height,100);planes->uv.assign(width*(height/2),128);
  fixture->planes=planes;fixture->pixels.clear();tile.buffer=nullptr;
  auto draw=freej_gpu::freeze_layers(screen,1,true);
  check(draw.size()==1 && draw[0].frame && draw[0].frame->planes,"plane fixture");
  const auto expected=planes->rgb();
  bool bounded=true;
  for(unsigned count:{1,8,257,513}) {
    freej_gpu::CanvasInput input;input.width=width;input.height=height;input.clear=true;
    input.draws.assign(count,draw[0]);active=peak=total=0;watching=true;
    auto output=freej_gpu::replay_cpu(input,{});
    watching=false;
    check(output && output->pixels==expected,"fallback pixel identity");
    std::cout<<"draws="<<count<<" full_sized_allocations="<<total<<" peak="<<peak<<" retained="<<active<<'\n';
    bounded=bounded && peak<=4 && active<=1;
  }
  check(bounded,"fallback expanded the whole NV12 stack");
  freej_gpu::CanvasInput invalid;invalid.width=width;invalid.height=height;invalid.clear=true;
  invalid.draws.assign(513,draw[0]);
  auto bad=std::make_shared<freej_engine::Frame>(*publication);
  auto malformed=std::make_shared<freej_media::Nv12>(*planes);malformed->uv.clear();bad->planes=malformed;
  invalid.draws.back().frame=bad;invalid.draws.back().cpu_frame=bad;
  active=peak=total=0;watching=true;bool rejected=false;
  try{freej_gpu::replay_cpu(invalid,{});}catch(const std::runtime_error&){rejected=true;}
  watching=false;check(rejected && !total,"invalid last draw allocated RGB before validation");
  std::vector<std::uint32_t> overridden(width*height,0xff33bb99);
  tile.buffer=overridden.data();
  {
    std::lock_guard<Layer> lock(tile);
    auto cpu=freej_engine::FrameAccess::layer(tile);
    check(cpu && cpu->pixels==expected,"CPU consumer received no populated publication");
    check(tile.buffer==overridden.data(),"CPU materialization replaced explicit buffer");
    check(publication->pixels.empty(),"CPU materialization changed frozen plane lease");
  }
  auto mismatch=freej_gpu::freeze_layers(screen,1,true);
  check(mismatch.size()==1 && !mismatch[0].frame && mismatch[0].cpu_frame &&
    mismatch[0].cpu_frame->pixels==overridden,"buffer mismatch fallback lost explicit pixels");
  tile.buffer=nullptr;
  auto restored=freej_gpu::freeze_layers(screen,1,true);
  check(restored.size()==1 && restored[0].frame==publication && restored[0].cpu_frame==publication &&
    restored[0].cpu_reason.empty() && restored[0].frame->pixels.empty(),
    "restoring original buffer lost unchanged plane publication");
  screen.rem_layer(&tile);
  std::cout<<"PASS bounded NV12 fallback, validate-before-allocation, owned CPU view and explicit buffer\n";
  return 0;
}catch(const std::exception &error){watching=false;std::cerr<<"FAIL "<<error.what()<<'\n';return 1;}
