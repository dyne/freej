#include "gpu/live.h"
#include "gpu/cpu_replay.h"
#include "engine/frame_diagnostics.h"
#include "replay_fixture.h"
#include <sdl_screen.h>
#include <blitter.h>
#include <iostream>
#include <video_encoder.h>
#include <SDL3_image/SDL_image.h>
#include <condition_variable>
#include <fstream>
#include <mutex>
#include <filesystem>
#include <thread>
using namespace freej_gpu;
using freej_gpu_test::require;
using freej_engine::FrameAccess;
struct Encoded {
 std::mutex mutex;std::condition_variable cv;unsigned count=0;
 std::vector<unsigned char> bytes;freej_engine::FrameLease frame;
};
struct Encoder:VideoEncoder {
 std::shared_ptr<Encoded> result;unsigned w=0,h=0;
 explicit Encoder(std::shared_ptr<Encoded> value):result(std::move(value)){}
 bool init(ViewPort *value)override{
  screen=value;use_audio=false;w=(value->geo.w+1)&~1u;h=(value->geo.h+1)&~1u;
  return configure_frame(value->geo.w,value->geo.h,w,h,0,0);
 }
 int encode_frame()override{
  std::lock_guard lock(result->mutex);
  result->bytes.clear();
  for(auto [ptr,size]:{std::pair{enc_y,w*h},std::pair{enc_u,w*h/4},std::pair{enc_v,w*h/4}}) {
   auto *p=static_cast<unsigned char*>(ptr);result->bytes.insert(result->bytes.end(),p,p+size);
  }
  result->frame=FrameAccess::viewport(*screen);++result->count;result->cv.notify_all();return 0;
 }
};
freej_engine::FrameLease observe(ViewPort &screen){FrameAccess::capture(screen,true);return FrameAccess::viewport(screen);}
void equal(const freej_engine::FrameLease &frame,const std::vector<std::uint32_t> &expected,const char *why){
 require(frame && frame->pixels==expected,why);
 require(frame->layout.stride_bytes==std::size_t(frame->layout.width)*4,"packed snapshot pitch");
 require(frame->layout.format==freej_engine::FrameFormat::bgra32,"consumer BGRA tag");
}
int main(int argc,char **argv)try{
 require(argc==4,"observe arguments");
 if(std::string(argv[3])!="no-bridge")enable_live();
 require(!SDL_WasInit(SDL_INIT_EVENTS),"worker CPU control starts without SDL events");
 std::exception_ptr cpu_worker_failure;
 std::thread cpu_worker([&]{
  try{
   SdlScreen offscreen(true);require(offscreen.init(7,5,32),"worker CPU viewport without SDL events");
   offscreen.clear();offscreen.blit_layers();observe(offscreen);
   require(FrameAccess::viewport(offscreen)->pixels==std::vector<std::uint32_t>(35),"worker CPU observations");
  }catch(...){cpu_worker_failure=std::current_exception();}
 });cpu_worker.join();
 if(cpu_worker_failure)std::rethrow_exception(cpu_worker_failure);
 SdlScreen screen;require(screen.init(17,11,32),"live init");
 freej_gpu_test::Tile tile(1,17,11,true);
 require(screen.add_layer(&tile),"attach");tile.publish(1);require(tile.set_blit("SDL"),"mode");
 screen.clear();screen.blit_layers();
 if(std::string(argv[3])=="no-bridge")screen.show();
 else {
  equal(observe(screen),FrameAccess::layer(tile)->pixels,"capture before first presentation");
  require(live_stats(screen).presents==0,"capture must not present");
  screen.show();
 }
 require(live_stats(screen).presents==1,"actual GPU presentation required");
 auto observed=observe(screen);
 auto expected=capture_live(screen);
 require(observed && expected && observed->pixels==expected->pixels,"forced capture must observe current GPU canvas");
 equal(observed,FrameAccess::layer(tile)->pixels,"current source copy");
 const auto first=observed;const auto first_pixels=first->pixels;
 require(observed->timestamp.count()>0 && observed->timestamp==expected->timestamp,"logical capture timestamp");
 require(observe(screen)==observed,"one immutable observation per generation");
 require(live_stats(screen).costs.download_bytes==17*11*4,"one synchronized download");
 require(live_stats(screen).cpu_composites==0,"capture must not create CPU shadow composition");
 const auto destination=std::filesystem::path(argv[1]);std::filesystem::create_directories(destination);
#ifdef WITH_GD
 auto saved=destination/"saved.png";auto file=saved.string();screen.save_frame(file.data());
 auto *png=IMG_Load(file.c_str());require(png,"saved PNG exists");
 auto *native=SDL_ConvertSurface(png,SDL_PIXELFORMAT_ARGB8888);require(native,"saved PNG channels");
 for(unsigned y=0;y<11;++y)for(unsigned x=0;x<17;++x)
  require((*(reinterpret_cast<std::uint32_t*>(static_cast<unsigned char*>(native->pixels)+y*native->pitch)+x)&0xffffff)==(first_pixels[y*17+x]&0xffffff),"saved pixels");
 SDL_DestroySurface(native);SDL_DestroySurface(png);
 require(live_stats(screen).cpu_composites==0,"save_frame is an immutable observation");
 auto invalid=(destination/"absent-parent"/"failed.png").string();
 screen.save_frame(invalid.data());
 require(!std::filesystem::exists(invalid),"screenshot open failure returns safely");
 bool saved_frame=true;
#else
 bool saved_frame=false;
#endif
 auto result=std::make_shared<Encoded>();auto *encoder=new Encoder(result);
 require(screen.add_encoder(encoder),"actual encoder activation");
 {
  std::unique_lock lock(result->mutex);
  require(result->cv.wait_for(lock,std::chrono::seconds(5),[&]{return result->count>0;}),"encoder worker settled");
  require(result->frame && result->frame->pixels==first_pixels,"encoder lease sees requested frame");
 }
 // The reference executes the same real encoder converter on the independent
 // CPU compositor, including odd-sized padding and YUV channel interpretation.
 SdlScreen cpu(true);require(cpu.init(17,11,32),"encoder reference viewport");
 freej_gpu_test::Tile cpu_tile(1,17,11,true);require(cpu.add_layer(&cpu_tile),"reference attach");
 cpu_tile.publish(1);require(cpu_tile.set_blit("SDL"),"reference mode");
 CpuReplay cpu_measure;
 {CpuReplay::Binding bind(cpu_measure);cpu.clear();cpu.blit_layers();}
 require(cpu_measure.counters[CpuReplay::placement].calls>0,"CPU placement instrumentation control");
 observe(cpu);
 auto reference=std::make_shared<Encoded>();Encoder cpu_encoder(reference);
 require(cpu_encoder.init(&cpu),"reference converter init");cpu_encoder.thread_loop();
 {
  std::lock_guard lock(result->mutex);require(result->bytes==reference->bytes,"actual encoder YUV bytes match CPU");
 }
 require(cpu.lock(),"lock independent CPU surface");
 bool foreign_surface=false,foreign_coords=false,foreign_capture=false;
 try{screen.get_surface();}catch(const std::logic_error&){foreign_surface=true;}
 try{screen.coords(0,0);}catch(const std::logic_error&){foreign_coords=true;}
 try{observe(screen);}catch(const std::logic_error&){foreign_capture=true;}
 cpu.unlock();
 require(foreign_surface&&foreign_coords&&foreign_capture,"foreign viewport lock must reject GPU observations explicitly");
 tile.publish(2);screen.blit_layers();FrameAccess::capture(screen);
 auto second=FrameAccess::viewport(screen);equal(second,FrameAccess::layer(tile)->pixels,"encoder next-generation capture");
 require(second!=first && second->generation>first->generation,"new generation identity");
 require(first->pixels==first_pixels,"retained encoder lease stays immutable");screen.show();
 screen.reset();require(!FrameAccess::viewport(screen),"last encoder detach clears published capture");
 require(screen.add_layer(&tile),"reattach after real reset");require(tile.set_blit("SDL"),"reattach mode");
 const auto display_only=live_stats(screen);
 CpuReplay display_measure;
 {
  CpuReplay::Binding bind(display_measure);
  tile.publish(3);screen.blit_layers();FrameAccess::capture(screen);screen.show();
 }
 require(live_stats(screen).costs.download_bytes==display_only.costs.download_bytes &&
         live_stats(screen).cpu_composites==0,"detached display-only has zero downloads and CPU composites");
 require(display_measure.counters[CpuReplay::placement].calls==0 &&
         display_measure.counters[CpuReplay::blend].calls==0,"display-only invokes no CPU placement or blend");
 stamp_live_for_test(screen,std::chrono::nanoseconds(42));tile.publish(4);screen.blit_layers();
 auto same_clock1=observe(screen);equal(same_clock1,FrameAccess::layer(tile)->pixels,"clock collision first");
 stamp_live_for_test(screen,std::chrono::nanoseconds(42));tile.publish(5);screen.blit_layers();
 auto same_clock2=observe(screen);equal(same_clock2,FrameAccess::layer(tile)->pixels,"clock collision second");
 require(same_clock1!=same_clock2 && same_clock1->timestamp==same_clock2->timestamp &&
         same_clock1->generation!=same_clock2->generation,"generation identity is independent of timestamp");
 auto picture_owner=std::make_shared<int>(1);
 std::vector<std::uint32_t> picture(17*11,0x2173b9e5);picture[0]=0x00ff1133;
 require(screen.picture_frame(picture,17,11,picture_owner.get(),picture_owner),"live Picture attach");
 screen.blit_layers();equal(observe(screen),picture,"raw Picture override");
 picture_owner.reset();tile.active=false;screen.blit_layers();
 equal(observe(screen),std::vector<std::uint32_t>(17*11),"Picture expiry clears partial history");
 screen.resize(31,13);
 screen.show();require(capture_live(screen)->pixels==std::vector<std::uint32_t>(31*13),"resize present before composition");
 auto resized=observe(screen);equal(resized,std::vector<std::uint32_t>(31*13),"resize observation before composition");
 require(first->pixels==first_pixels && first->layout.width==17,"old lease survives resize/detach");
 screen.clear();screen.show();
 require(capture_live(screen)->pixels==std::vector<std::uint32_t>(31*13),"clear present before composition");
 equal(observe(screen),std::vector<std::uint32_t>(31*13),"clear observation before composition");
 auto *raw=static_cast<std::uint32_t*>(screen.get_surface());require(raw,"mutable view");
 raw[1]=0x0071a3e5;require(screen.coords(1,0)==raw+1,"coords pitch and write-through");
 const auto mutable_downloads=live_stats(screen).costs.download_bytes;
 screen.blit_layers();auto mutable_frame=observe(screen);require(mutable_frame->pixels[1]==raw[1],"mutable no-clear frame");
 require(live_stats(screen).costs.download_bytes==mutable_downloads,"known CPU pixels never download");
 {
  namespace observation=freej_engine::observation;
  observation::Ledger ledger(64,2);
  {
   struct Stop {~Stop(){observation::active.store(nullptr);}} stop;
   observation::active.store(&ledger);
   require(observe(screen)==mutable_frame,"repeat observation preserves immutable lease");
  }
  const auto spans=ledger.spans();
  const auto packed=std::count_if(spans.begin(),spans.end(),[](const auto &span){return span.stage==observation::Stage::pack;});
  std::cout<<"OBSERVE_CPU repeat_packs="<<packed<<"\n";
  require(!packed,"unchanged CPU observation packed the writable surface again");
 }
 screen.show();raw[2]=0xff9371a3;screen.blit_layers();
 require(observe(screen)->pixels[2]==raw[2],"retained raw pointer writes survive later no-clear frames");
 require(live_stats(screen).cpu_composites==2,"mutable consumer preselects one CPU composition per tick");
 auto gpu_copy=capture_live(screen);require(gpu_copy->pixels==observe(screen)->pixels,"mutable CPU upload reaches logical GPU target");
 screen.clear();equal(observe(screen),std::vector<std::uint32_t>(31*13),"mutable clear write-through");
 cpu.rem_layer(&cpu_tile);
 screen.rem_layer(&tile);
 {
  SdlScreen teardown;require(teardown.init(9,7,32),"multi encoder teardown viewport");
  require(teardown.add_encoder(new Encoder(std::make_shared<Encoded>())),"teardown encoder1");
  require(teardown.add_encoder(new Encoder(std::make_shared<Encoded>())),"teardown encoder2");
 }
 std::ofstream(destination/"observed.json")<<"{\"savedFrameExecuted\":"<<(saved_frame?"true":"false")
  <<",\"forcedCapture\":true,\"encoderConversion\":true,\"pictureExpiry\":true,\"mutableCpuComposites\":2,\"multiEncoderTeardown\":true}\n";
 std::cout<<"gpu-observe: capture, encoder, leases, Picture, mutable writes, teardown passed; save_frame="<<saved_frame<<"\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<"\n";return 1;}
