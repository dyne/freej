#include "gpu/live.h"
#include "gpu/replay.h"
#include "engine/live_viewport.h"
#include "replay_fixture.h"
#include <sdl_screen.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <thread>
using namespace freej_gpu;
using freej_gpu_test::require;
namespace {
struct Raster:Layer {
  std::vector<std::uint32_t> pixels;
  Raster(std::uint32_t color):pixels(17*9,color){geo.init(17,9,32);opened=true;publish_frame(pixels.data());}
  void *feed() override{return pixels.data();}
};
void ppm(const std::filesystem::path &path,unsigned w,unsigned h,const std::vector<std::uint32_t> &pixels){
  std::ofstream out(path,std::ios::binary);out<<"P6\n"<<w<<" "<<h<<"\n255\n";
  for(auto p:pixels){const char rgb[]={char(p>>16),char(p>>8),char(p)};out.write(rgb,3);}
}
SDL_Window *new_window(const std::set<SDL_Window*> &known){
  int count=0;auto **all=SDL_GetWindows(&count);SDL_Window *result=nullptr;
  for(int n=0;n<count;++n)if(!known.contains(all[n]))result=all[n];
  SDL_free(all);require(result,"new live window");return result;
}
std::vector<std::uint32_t> visible(SDL_Window *w,unsigned width,unsigned height){
  auto props=SDL_GetWindowProperties(w);
  auto *display=static_cast<Display*>(SDL_GetPointerProperty(props,SDL_PROP_WINDOW_X11_DISPLAY_POINTER,nullptr));
  auto id=SDL_GetNumberProperty(props,SDL_PROP_WINDOW_X11_WINDOW_NUMBER,0);
  require(display&&id,"X11 identity");XSync(display,False);
  auto *image=XGetImage(display,id,0,0,width,height,AllPlanes,ZPixmap);require(image,"paired window capture");
  std::vector<std::uint32_t> result(width*height);
  for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)result[y*width+x]=XGetPixel(image,x,y)&0xffffff;
  XDestroyImage(image);return result;
}
void check(SdlScreen &screen,SDL_Window *window,const std::filesystem::path &path,
           const freej_engine::FrameLease &expected){
  auto actual=capture_live(screen);require(actual&&actual->pixels==expected->pixels,"independent CPU output bytes");
  for(auto [suffix,frame]:{std::pair{"-cpu.argb",expected},std::pair{"-gpu.argb",actual}}){
    std::ofstream bytes(path.string()+suffix,std::ios::binary);
    bytes.write(reinterpret_cast<const char*>(frame->pixels.data()),frame->pixels.size()*4);
  }
  auto want=expected->pixels;for(auto &p:want)p&=0xffffff;
  std::vector<std::uint32_t> got;const auto deadline=SDL_GetTicks()+5000;
  do{screen.show();SDL_PumpEvents();got=visible(window,screen.geo.w,screen.geo.h);}
  while(got!=want && SDL_GetTicks()<deadline);
  ppm(path.string()+"-cpu.ppm",screen.geo.w,screen.geo.h,expected->pixels);
  ppm(path.string()+"-gpu.ppm",screen.geo.w,screen.geo.h,actual->pixels);
  ppm(path.string()+"-window.ppm",screen.geo.w,screen.geo.h,got);
  require(got==want,"paired visible output bytes");
}
freej_engine::FrameLease compose(SdlScreen &screen,Raster &source,bool clear){
  require(screen.add_layer(&source),"attach one owner at a time");require(source.set_blit("SDL"),"copy mode");
  // Ordinary layers stay with their owning list; the picture case below uses
  // cloned immutable references without sharing any mutable layer object.
  CanvasInput in;in.width=screen.geo.w;in.height=screen.geo.h;in.clear=clear;
  in.draws=freeze_layers(screen,1,true);
  auto expected=replay_cpu(in,{});
  if(clear)screen.clear();screen.blit_layers();screen.show();
  return expected;
}
}
int main(int argc,char **argv)try{
  require(argc==4,"driver destination font mode");
  std::filesystem::path dest=argv[1];std::filesystem::create_directories(dest);
  if(std::string(argv[3])!="no-bridge")enable_live();
  SdlScreen a,b;require(a.init(80,60,32),"first output");auto *wa=new_window({});
  for(int n=0;n<3;++n){SdlScreen unused;require(unused.init(23,19,32),"detach before first compose");}
  require(b.init(80,60,32),"second output");auto *wb=new_window({wa});
  SDL_SetWindowPosition(wa,0,0);SDL_SetWindowPosition(wb,120,0);SDL_SyncWindow(wa);SDL_SyncWindow(wb);
  Raster shared(0xffcd4317),distinct(0xff179b53);
  require(freej_engine::FrameAccess::layer(shared)->generation==freej_engine::FrameAccess::layer(distinct)->generation,"same generation distinct incarnations");
  freej_engine::FrameStore picture_store;
  std::vector<std::uint32_t> picture_pixels(80*60,0xffb16d25);
  for(unsigned y=0;y<60;++y)for(unsigned x=0;x<80;++x)
    picture_pixels[y*80+x]=0xff000000|((x*3)<<16)|((y*4)<<8)|(x^y);
  picture_store.publish(picture_store.prepare(picture_pixels.data(),{80,60,80*4,freej_engine::FrameFormat::rgba32}));
  auto picture=picture_store.acquire();
  bool worker_rejected=false;
  std::thread worker([&]{try{compose_live_picture(a,picture,{});}catch(const std::logic_error&){worker_rejected=true;}});
  worker.join();require(worker_rejected,"worker immutable submission rejected before viewport access");
  freej_engine::live_cpu_access.push_back({&a});bool locked_rejected=false;
  try{compose_live_picture(a,picture,{});}catch(const std::logic_error&){locked_rejected=true;}
  freej_engine::live_cpu_access.pop_back();require(locked_rejected,"immutable submission respects CPU access guard");
  for(auto *screen:{&a,&b}){
    screen->clear();compose_live_picture(*screen,picture,std::chrono::nanoseconds(101));screen->show();
  }
  auto ea=picture,eb=picture;
  require(live_stats(a).presents&&live_stats(b).presents,"actual GPU presentation required");
  require(live_stats(a).device_epoch==live_stats(b).device_epoch,"shared actual device epoch");
  require(live_stats(a).output_identity!=live_stats(b).output_identity,"separate output lifetime identity");
  require(live_stats(a).committed_serial!=live_stats(b).committed_serial,"separate committed targets");
  require(crossed_live_present_for_test(a,b),"crossed live target rejected");
  require(live_stats(a).costs.upload_bytes+live_stats(b).costs.upload_bytes==80*60*4,"one upload shared immutable generation");
  require(!live_stats(a).costs.download_bytes&&!live_stats(b).costs.download_bytes,"display-only zero downloads");
  require(capture_live(a)->timestamp==std::chrono::nanoseconds(101)&&capture_live(b)->timestamp==std::chrono::nanoseconds(101),"shared frame timestamp");
  check(a,wa,dest/"shared-a",ea);check(b,wb,dest/"shared-b",eb);
  require(SDL_SetWindowSize(wb,60,80),"independent drawable size");SDL_SyncWindow(wb);SDL_PumpEvents();
  std::vector<std::uint32_t> scaled_expected(60*80);
  auto *from=SDL_CreateSurfaceFrom(80,60,SDL_PIXELFORMAT_ARGB8888,picture_pixels.data(),80*4);
  auto *to=SDL_CreateSurfaceFrom(60,80,SDL_PIXELFORMAT_ARGB8888,scaled_expected.data(),60*4);
  require(from&&to&&SDL_SetSurfaceBlendMode(from,SDL_BLENDMODE_NONE)&&
          SDL_BlitSurfaceScaled(from,nullptr,to,nullptr,SDL_SCALEMODE_NEAREST),"CPU drawable scale");
  SDL_DestroySurface(to);SDL_DestroySurface(from);
  for(auto &p:scaled_expected)p&=0xffffff;
  std::vector<std::uint32_t> scaled;const auto scale_deadline=SDL_GetTicks()+5000;
  do{b.show();SDL_PumpEvents();scaled=visible(wb,60,80);}while(scaled!=scaled_expected&&SDL_GetTicks()<scale_deadline);
  require(scaled==scaled_expected,"shared picture independent drawable");
  ppm(dest/"shared-scaled-window.ppm",60,80,scaled);
  ppm(dest/"shared-scaled-cpu.ppm",60,80,scaled_expected);
  require(SDL_SetWindowSize(wb,80,60),"restore drawable");SDL_SyncWindow(wb);SDL_PumpEvents();
  // Distinct ordinary layers remain in their own lists for their full lifetime.
  ea=compose(a,shared,true);eb=compose(b,distinct,true);
  // Completion/readback has settled the frames. Alternating sources must never
  // reuse the other view's target/history or confuse equal generation numbers.
  for(int tick=0;tick<6;++tick){
    CanvasInput ia;ia.width=a.geo.w;ia.height=a.geo.h;ia.clear=true;ia.draws=freeze_layers(a,1,true);
    CanvasInput ib;ib.width=b.geo.w;ib.height=b.geo.h;ib.clear=true;ib.draws=freeze_layers(b,1,true);
    ea=replay_cpu(ia,{});eb=replay_cpu(ib,{});
    a.clear();a.blit_layers();a.show();b.clear();b.blit_layers();b.show();
    check(a,wa,dest/("alternate-a-"+std::to_string(tick)),ea);
    check(b,wb,dest/("alternate-b-"+std::to_string(tick)),eb);
  }
  const auto before=live_stats(a),before_b=live_stats(b);
  require(before.costs.upload_bytes+before_b.costs.upload_bytes==80*60*4+2*17*9*4,"one upload each distinct immutable source");
  b.resize(60,80);SDL_SyncWindow(wb);SDL_PumpEvents();
  CanvasInput resized;resized.width=60;resized.height=80;resized.clear=true;resized.draws=freeze_layers(b,1,true);
  eb=replay_cpu(resized,{});b.clear();b.blit_layers();b.show();
  check(b,wb,dest/"resized-b",eb);check(a,wa,dest/"unchanged-a",ea);
  require(live_stats(a).frames==before.frames,"other frame identity unchanged after resize");
  require(live_stats(a).costs.upload_bytes+live_stats(b).costs.upload_bytes==80*60*4+2*17*9*4,"resize retains uploaded leases");
  // Preserve a separate history while changing clipping on only one view.
  distinct.geo.x=55;distinct.geo.y=76;
  CanvasInput history;history.width=60;history.height=80;history.draws=freeze_layers(b,1,true);
  eb=replay_cpu(history,eb);b.blit_layers();b.show();
  check(b,wb,dest/"history-clipped-b",eb);check(a,wa,dest/"history-untouched-a",ea);
  // Independent devices must upload separately and reject crossed epochs.
  DeviceOwner x,y;x.start(Mode::vulkan);y.start(Mode::vulkan);
  require(x.state()==DeviceState::ready&&y.state()==DeviceState::ready,"disjoint devices");
  FrameToken old;
  std::uint64_t device_uploads=0;
  auto device_case=[&](DeviceOwner &owner){
    HistoryCanvas canvas(owner,99,[](auto*){});CanvasInput input;input.width=80;input.height=60;input.clear=true;input.picture=picture;
    require(canvas.begin(input)&&canvas.submit(),"independent device picture submit");
    auto capture=canvas.capture();require(capture&&capture->pixels==picture->pixels,"independent device exact bytes");
    const auto stem=dest/("device-"+std::to_string(owner.generation()));
    ppm(stem.string()+"-gpu.ppm",80,60,capture->pixels);ppm(stem.string()+"-cpu.ppm",80,60,picture->pixels);
    std::ofstream bytes(stem.string()+".argb",std::ios::binary);
    bytes.write(reinterpret_cast<const char*>(capture->pixels.data()),capture->pixels.size()*4);
    std::ofstream identity(stem.string()+".json");identity<<"{\"epoch\":"<<canvas.committed().epoch<<",\"output\":"<<canvas.committed().output<<",\"serial\":"<<canvas.committed().serial<<",\"revision\":"<<canvas.revision()<<"}\n";
    owner.operate(owner.generation(),[&](auto *device){
    const auto props=SDL_GetGPUDeviceProperties(device);
    using freej_gpu_test::Json;
    std::ofstream metadata(stem.string()+"-driver.json");
    metadata<<Json(Json::Object{{"backend",SDL_GetGPUDeviceDriver(device)},
      {"device",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_NAME_STRING,"unknown")},
      {"driver",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING,"unknown")},
      {"version",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING,"unknown")},
      {"info",SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_DRIVER_INFO_STRING,"unknown")}}).dump()<<'\n';
    auto &pool=owner.resources(owner.generation());
    FrozenDraw draw;draw.frame=freej_engine::FrameAccess::layer(shared);
    draw.image={draw.frame->source_incarnation,owner.generation(),draw.frame->generation,draw.frame->layout};
    auto p=pool.begin(100,80,60,false,{draw});require(bool(p.token),"separate device admission");
    require(pool.submit(p.token,[](auto*,auto*,const auto&){}),"separate device submit");
    auto q=pool.begin(101,80,60,false,{});require(bool(q.token),"same size other output");
    bool encoded=false;
    require(!pool.submit_history(q.token,p.token,[&](auto*,auto*,auto*,auto*,const auto&){encoded=true;} )&&!encoded,"crossed equal-size history rejected");
    require(pool.present(p.token,wa)==ResourcePool::Present::failed,"unbound window rejected");
    require(pool.bind_window(100,wa)&&pool.bind_window(101,wb),"explicit lifetime binding");
    require(pool.present(p.token,wb)==ResourcePool::Present::failed,"crossed target rejected");
    if(old)require(!pool.release(old),"cross-device token rejected");
    old=p.token;require(pool.cancel(q.token)&&pool.release(p.token)&&pool.drain(),"settled independent device");
    pool.detach(100);require(pool.present(p.token,wa)==ResourcePool::Present::failed,"detached token rejected");
    require(pool.bind_window(102,wa),"detach removes old binding");pool.detach(102);
    require(pool.bind_window(103,wa),"detach before admission removes binding");pool.detach(103);
    require(pool.uploads().upload_bytes==80*60*4+17*9*4,"one upload per immutable source per device");
    device_uploads+=pool.uploads().upload_bytes;
  });};device_case(x);device_case(y);
  std::ofstream out(dest/"stats.json");out<<"{\"frames_a\":"<<live_stats(a).frames<<",\"frames_b\":"<<live_stats(b).frames
    <<",\"uploads\":"<<live_stats(a).costs.upload_bytes+live_stats(b).costs.upload_bytes<<",\"distinct_device_uploads\":"<<device_uploads
    <<",\"epoch\":"<<live_stats(a).device_epoch<<",\"output_a\":"<<live_stats(a).output_identity<<",\"output_b\":"<<live_stats(b).output_identity
    <<",\"serial_a\":"<<live_stats(a).committed_serial<<",\"serial_b\":"<<live_stats(b).committed_serial
    <<",\"source_a\":"<<freej_engine::FrameAccess::layer(shared)->source_incarnation<<",\"source_b\":"<<freej_engine::FrameAccess::layer(distinct)->source_incarnation
    <<",\"source_generation\":"<<freej_engine::FrameAccess::layer(shared)->generation<<",\"presented_a\":"<<live_stats(a).presented_frame<<",\"presented_b\":"<<live_stats(b).presented_frame<<"}\n";
  std::cout<<"gpu-multi-output: shared leases, distinct sources, resize, target/history isolation and disjoint devices passed\n";
  a.rem_layer(&shared);b.rem_layer(&distinct);
  return 0;
}catch(const std::exception &e){std::cerr<<e.what()<<'\n';return 1;}
