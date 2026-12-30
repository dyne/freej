#include "gpu/live.h"
#include "gpu/record_live.h"
#include "engine/surface_lock.h"
#include "gpu/replay.h"
#include "replay_fixture.h"
#include <sdl_screen.h>
#include <context.h>
#include <jsparser.h>
#include <filter.h>
#include <filter_instance.h>
#include <controller.h>
#include <video_encoder.h>
#ifdef WITH_GD
#include <SDL3_image/SDL_image.h>
#endif
#include "editor/show.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <dlfcn.h>
#include <iostream>
#include <fstream>
#include <filesystem>
#include <cstring>
using namespace freej_gpu;
using freej_gpu_test::require;
using freej_edit::Json;
using freej_engine::FrameAccess;
namespace {
unsigned audio_calls=0;
std::vector<float> audio_first;
std::vector<int> audio_sizes;
}
extern "C" bool SDLCALL SDL_PutAudioStreamData(SDL_AudioStream *stream,const void *data,int bytes) {
 using Put=bool(SDLCALL*)(SDL_AudioStream*,const void*,int);
 static auto real=reinterpret_cast<Put>(dlsym(RTLD_NEXT,"SDL_PutAudioStreamData"));
 if(!real)return false;
 const bool ok=real(stream,data,bytes);
 if(ok){++audio_calls;float first=0;if(bytes>=4)std::memcpy(&first,data,4);audio_first.push_back(first);audio_sizes.push_back(bytes);}
 return ok;
}
namespace {
struct Plain:Layer {
 int id;std::vector<std::uint32_t> input;
 Plain(int n,int w,int h):id(n),input(w*h){geo.init(w,h,32);opened=true;type=Layer::VIDEOLAYER;}
 void *feed()override{throw std::logic_error("settled video source was reevaluated");}
 void publish(unsigned tick){
  for(unsigned y=0;y<geo.h;++y)for(unsigned x=0;x<geo.w;++x)
   input[y*geo.w+x]=(id==3?0x7f000000:0xff000000)|(((id*43+tick*17+x*7)&255)<<16)|
       (((id*17+tick*3+y*29)&255)<<8)|((id*71+x*13+y*3)&255);
  publish_frame(input.data());
 }
};
struct Stateful:Filter {
 unsigned calls=0;
 Stateful(){set_name("stateful-fallback-oracle");}
 int type()override{return 0;}
 void init_parameters(Linklist<Parameter>&)override{}
 void update(FilterInstance*,double,std::uint32_t *source,std::uint32_t *dest)override{
  ++calls;for(int n=0;n<bytesize/4;++n)dest[n]=source[n]^(calls<<16);
 }
};
struct CounterController:Controller {
 unsigned calls=0;
 int poll()override{++calls;return 0;}
 int dispatch()override{return 0;}
};
struct LeaseEncoder:VideoEncoder {
 bool init(ViewPort *value)override{
  screen=value;use_audio=false;
  return configure_frame(value->geo.w,value->geo.h,(value->geo.w+1)&~1u,(value->geo.h+1)&~1u,0,0);
 }
 int encode_frame()override{return 0;}
};
unsigned cpu_throws=0;
void throwing_cpu_operator(void*,void*,int,Linklist<Parameter>*) {
 ++cpu_throws;throw std::runtime_error("CPU_CALLBACK_THROW");
}
void wave(const std::filesystem::path &path) {
 std::ofstream out(path,std::ios::binary);
 const auto u16=[&](unsigned n){out.put(char(n));out.put(char(n>>8));};
 const auto u32=[&](unsigned n){u16(n&65535);u16(n>>16);};
 out.write("RIFF",4);u32(36+48000*2);out.write("WAVEfmt ",8);u32(16);u16(1);u16(1);
 u32(48000);u32(96000);u16(2);u16(16);out.write("data",4);u32(96000);
 for(unsigned n=0;n<48000;++n)u16((n/1920+1)*1000);
}
SDL_Window *window(){
 int n=0;auto **all=SDL_GetWindows(&n);require(n==1,"one retained window");
 auto *w=all[0];SDL_free(all);return w;
}
void check_window(SDL_Window *w,const freej_engine::FrameLease &frame){
 auto props=SDL_GetWindowProperties(w);
 auto *d=static_cast<Display*>(SDL_GetPointerProperty(props,SDL_PROP_WINDOW_X11_DISPLAY_POINTER,nullptr));
 auto id=SDL_GetNumberProperty(props,SDL_PROP_WINDOW_X11_WINDOW_NUMBER,0);
 const auto deadline=SDL_GetTicks()+5000;bool ok=false;
 do{
  SDL_PumpEvents();XSync(d,False);
  auto *image=XGetImage(d,id,0,0,frame->layout.width,frame->layout.height,AllPlanes,ZPixmap);
  require(image,"actual CPU/GPU window capture");ok=true;
  for(unsigned y=0;y<frame->layout.height;++y)for(unsigned x=0;x<frame->layout.width;++x)
   ok=ok&&((XGetPixel(image,x,y)&0xffffff)==(frame->pixels[y*frame->layout.width+x]&0xffffff));
  XDestroyImage(image);
 }while(!ok&&SDL_GetTicks()<deadline);
 require(ok,"actual window matches committed frame");
}
void writable_operator(void *source,void *destination,int bytes,Linklist<Parameter>*) {
 auto *in=static_cast<std::uint32_t*>(source),*out=static_cast<std::uint32_t*>(destination);
 for(int n=0;n<bytes/4;++n)out[n]=(in[n]^=0x0013579b);
}
void scratch_control() {
 SdlScreen cpu(true);require(cpu.init(7,5,32),"custom CPU scratch viewport");
 Plain tile(1,7,5);require(cpu.add_layer(&tile)&&tile.set_blit("XOR"),"custom CPU operator");
 tile.publish(0);tile.current_blit->fun=writable_operator;
 const auto lease=FrameAccess::layer(tile);const auto original=lease->pixels;
 CanvasInput input;input.width=7;input.height=5;input.clear=true;
 input.draws=freeze_layers(cpu,1,true);
 auto result=replay_cpu(input,{}),again=replay_cpu(input,{});
 auto expected=original;for(auto &pixel:expected)pixel^=0x0013579b;
 require(result&&again&&result->pixels==expected&&again->pixels==expected&&lease->pixels==original,
         "writable callback mutates isolated scratch only");
 cpu.rem_layer(&tile);std::cout<<"FALLBACK_SCRATCH isolated writable callback passed"<<std::endl;
}
void claim_control() {
 enable_live();claim_fault_for_test();
 SdlScreen screen;require(!screen.init(17,11,32),"forced claim fails before playback");
 int count=0;auto **all=SDL_GetWindows(&count);SDL_free(all);
 require(count==0,"failed claim leaves no native window");
 std::cout<<"FALLBACK_CLAIM forced claim returned cleanly"<<std::endl;
}
void recording_control(const std::filesystem::path &destination) {
 std::cout<<"FALLBACK_CONTROL recording"<<std::endl;
 enable_live();SdlScreen screen;require(screen.init(17,11,32),"recording viewport");
 Plain tile(3,7,5);require(screen.add_layer(&tile)&&tile.set_blit("SRCALPHA"),"recording source");
 struct Reset {SdlScreen &s;~Reset(){s.reset();}} reset{screen};
 struct Backend final:RecordingBackend {
  std::vector<RecordedFrame> frames;bool closed=false,slow=true;
  bool preflight(const RecordingConfig&)override{return true;}
  bool open()override{return true;}
  RecordingProgress write(const RecordedFrame &f)override{
   if(slow)return RecordingProgress::pending;frames.push_back(f);return RecordingProgress::complete;
  }
  RecordingProgress drain()override{return RecordingProgress::complete;}
  void close()noexcept override{closed=true;}
 };
 RecordingSink inactive;
 for(int n=0;n<3;++n) {
  tile.publish(n);screen.clear();stamp_live_for_test(screen,std::chrono::nanoseconds(121+n));screen.blit_layers();screen.show();
  require(record_live(screen,inactive,{}, {})==RecordingSubmit::inactive,"inactive recording");
 }
 require(live_stats(screen).costs.download_bytes==0,"display-only and inactive recording zero downloads");
 auto backend=std::make_shared<Backend>();RecordingSink sink;RecordingConfig c;
 c.width=17;c.height=11;c.time_base_num=1;c.time_base_den=25;c.capacity=1;
 c.format=freej_engine::FrameFormat::bgra32;
 RecordingStamp first;first.duration=1;first.revision=7;first.epoch=3;
 for(bool format:{false,true}) {
  auto bad=c;
  if(format)bad.format=freej_engine::FrameFormat::rgba32;
  else ++bad.width;
  auto invalid_backend=std::make_shared<Backend>();RecordingSink invalid;
  require(invalid.start(bad,invalid_backend),"incompatible recorder starts independently of the viewport");
  require(record_live(screen,invalid,first,{})==RecordingSubmit::failed && invalid_backend->closed,
    "incompatible viewport recording fails the episode");
  std::cout<<"RECORD_LAYOUT "<<(format?"format":"extent")<<" download_bytes="
    <<live_stats(screen).costs.download_bytes<<std::endl;
  require(live_stats(screen).costs.download_bytes==0,"incompatible recording materialized the GPU canvas");
 }
 c.channels=1;c.sample_rate=100;
 first.end_sample=4;
 const std::vector<float> audio_first={0.25f,0.5f,-0.25f,0.f},audio_second={-0.5f,0.f,0.25f,0.75f};
 require(sink.start(c,backend),"explicit recording opt-in");
 require(record_live(screen,sink,first,audio_first)==RecordingSubmit::queued,"stage committed canvas");
 auto downloads=live_stats(screen).costs.download_bytes;require(downloads==17*11*4,"one recording download");
 FrameAccess::capture(screen,true);
 auto recording_first=FrameAccess::viewport(screen);
 require(live_stats(screen).costs.download_bytes==downloads,"existing CPU consumer reuses recording generation");
 require(sink.poll()==RecordingProgress::pending,"slow codec pending");
 tile.publish(4);screen.clear();stamp_live_for_test(screen,std::chrono::nanoseconds(456));screen.blit_layers();screen.show();
 auto second=first;second.frame=1;second.pts=1;second.first_sample=4;second.end_sample=8;
 require(record_live(screen,sink,second,audio_second)==RecordingSubmit::backpressure,"file producer retry");
 require(live_stats(screen).costs.download_bytes==downloads,"pressure before readback");
 auto validation=capture_live(screen);
 require(validation && recording_first && recording_first->pixels!=validation->pixels,"paused preview observes the latest committed image");
#ifdef WITH_GD
 auto screenshot=(destination/"stalled-writer.png").string();
 screen.save_frame(screenshot.data());
 using Surface=std::unique_ptr<SDL_Surface,decltype(&SDL_DestroySurface)>;
 Surface png(IMG_Load(screenshot.c_str()),SDL_DestroySurface);
 require(bool(png),"screenshot during a stalled recording");
 Surface native(SDL_ConvertSurface(png.get(),SDL_PIXELFORMAT_ARGB8888),SDL_DestroySurface);
 require(native && native->w==17 && native->h==11,"screenshot extent and format");
 for(int y=0;y<11;++y) {
  const auto *pixels=reinterpret_cast<const std::uint32_t*>(static_cast<const unsigned char*>(native->pixels)+y*native->pitch);
  for(int x=0;x<17;++x)require((pixels[x]&0xffffff)==(validation->pixels[y*17+x]&0xffffff),"screenshot shares the paused preview pixels");
 }
#endif
 FrameAccess::capture(screen,true);
 auto recording_second=FrameAccess::viewport(screen);
 require(recording_second && recording_second->pixels==validation->pixels &&
   live_stats(screen).costs.download_bytes==2*downloads,"preview and screenshot reuse the second readback while writer stalls");
 backend->slow=false;sink.poll();
 require(record_live(screen,sink,second,audio_second)==RecordingSubmit::queued,"retry current committed canvas");
 for(int i=0;i<3 && sink.finish()==RecordingProgress::pending;++i){}
 require(backend->closed && sink.size()==0 && backend->frames.size()==2,"recording drain and release");
 for(unsigned n=0;n<2;++n) {
  const auto &written=backend->frames[n];const auto &stamp=n?second:first;
  require(written.id==n+1 && written.image==(n?recording_second:recording_first) &&
    written.audio==(n?audio_second:audio_first) && written.stamp.revision==stamp.revision &&
    written.stamp.epoch==stamp.epoch && written.stamp.frame==stamp.frame &&
    written.stamp.pts==stamp.pts && written.stamp.duration==stamp.duration &&
    written.stamp.first_sample==stamp.first_sample && written.stamp.end_sample==stamp.end_sample,
    "writer preserves shared immutable lease, exact stamp, and ordered audio");
  require(written.image->timestamp==std::chrono::nanoseconds(n?456:123),"preserve the committed observation timestamp");
 }
 c.channels=c.sample_rate=0;
 first.end_sample=0;
 {SdlScreen other;require(other.init(11,17,32),"recording shared device");
  hold_live_output_for_test(screen,true);
  struct Release {SdlScreen &s;~Release(){hold_live_output_for_test(s,false);}} release{screen};
  int generation=0;
  for(int n=0;n<8 && live_stats(screen).reason!="output-busy";++n) {
   generation=20+n;tile.publish(generation);screen.clear();screen.blit_layers();screen.show();
  }
  require(live_stats(screen).reason=="output-busy","recording real held compositor pressure");
  // Independent scalar oracle for the pending tick, which has not become the
  // display's committed texture. Production snapshot must recover frozen input.
  SdlScreen cpu(true);require(cpu.init(17,11,32),"recording pressure oracle");
  Plain reference(3,7,5);require(cpu.add_layer(&reference)&&reference.set_blit("SRCALPHA"),"recording pressure source");
  reference.publish(generation);cpu.clear();cpu.blit_layers();
  auto *pixels=static_cast<std::uint32_t*>(cpu.get_surface());std::vector<std::uint32_t> expected(pixels,pixels+17*11);
  auto held_backend=std::make_shared<Backend>();held_backend->slow=false;RecordingSink held;
  require(held.start(c,held_backend),"pressure recording start");
  require(record_live(screen,held,first,{})==RecordingSubmit::queued,"pending compositor tick recording");
  held.finish();held.finish();
  require(held_backend->frames.size()==1 && held_backend->frames[0].image->pixels==expected,
          "pressure recording matches current frozen tick, never stale output");cpu.reset();
 }
 auto locked_backend=std::make_shared<Backend>();RecordingSink locked;
 require(locked.start(c,locked_backend),"lock recording preflight");
 {freej_engine::SurfaceLock lock(screen);require(bool(lock),"real library surface lock");
  require(record_live(screen,locked,first,{})==RecordingSubmit::failed,"recording under library lock fails without waiting");}
 require(locked_backend->closed && locked.size()==0,"locked exit releases recorder");
 {
  enable_auto_live_for_test();
  SdlScreen recovery;require(recovery.init(17,11,32),"recording loss viewport");
  Plain source(1,17,11);require(recovery.add_layer(&source)&&source.set_blit("SDL"),"recording loss source");
  Reset cleanup{recovery};source.publish(31);
  recovery.clear();stamp_live_for_test(recovery,std::chrono::nanoseconds(901));recovery.blit_layers();
  require(live_stats(recovery).costs.gpu_commits==1 && !live_stats(recovery).costs.download_bytes,
    "submitted GPU frame before recording loss");
  auto recovered_backend=std::make_shared<Backend>();recovered_backend->slow=false;
  RecordingSink recovered;require(recovered.start(c,recovered_backend),"recording loss preflight");
  fault_live_for_test(recovery,LiveFault::snapshot_wait);
  require(record_live(recovery,recovered,first,{})==RecordingSubmit::queued,"recording recovers the submitted frame");
  const auto status=live_stats(recovery);
  require(status.cpu_device && status.cpu_composites==1 && status.reason=="snapshot-failure",
    "actual loss between submission and capture falls back once");
  recovered.finish();recovered.finish();
  require(recovered_backend->frames.size()==1,"recovered recording frame count");
  auto image=recovered_backend->frames.front().image;
  require(image && image->timestamp==std::chrono::nanoseconds(901) && image->pixels==FrameAccess::layer(source)->pixels,
    "recovered recording bytes and timestamp");
  FrameAccess::capture(recovery,true);
  require(FrameAccess::viewport(recovery)==image && live_stats(recovery).costs.download_bytes==status.costs.download_bytes,
    "later consumer shares the exact recovered CPU result");
  std::cout<<"RECORD_LOSS replay=1 bytes="<<status.costs.download_bytes<<std::endl;
  enable_live();
 }
 std::cout<<"RECORD_LIVE inactive=0 pressure=0 staged=2 retained=1 drained=1 software-Vulkan\n";
 std::cout<<"FALLBACK_CONTROL_END recording"<<std::endl;
}
Json observation_control(const std::string &name) {
 std::cout<<"FALLBACK_CONTROL "<<name<<std::endl;
 if(name.starts_with("forced"))enable_live();else enable_auto_live_for_test();
 SdlScreen screen;require(screen.init(17,11,32),"observation fault viewport");
 SdlScreen cpu(true);require(cpu.init(17,11,32),"observation independent CPU");
 Plain tile(3,7,5),reference(3,7,5);
 require(screen.add_layer(&tile)&&cpu.add_layer(&reference)&&tile.set_blit("SRCALPHA")&&reference.set_blit("SRCALPHA"),"observation source");
 struct Cleanup {std::function<void()> run;~Cleanup(){run();}} cleanup{[&]{screen.reset();cpu.reset();}};
 tile.publish(0);reference.publish(0);screen.clear();cpu.clear();screen.blit_layers();cpu.blit_layers();screen.show();
 require(live_stats(screen).presents==1,"initial observation GPU present");
 auto *w=window();bool threw=false;
 if(name=="encoder-present-loss") {
  tile.geo.x=reference.geo.x=2;tile.geo.y=reference.geo.y=1;tile.need_crop=reference.need_crop=true;
  tile.publish(1);reference.publish(1);screen.blit_layers();cpu.blit_layers();
  require(screen.add_encoder(new LeaseEncoder),"first real encoder capture after GPU-only history");
  auto lease=FrameAccess::viewport(screen);require(bool(lease),"encoder current capture");
  fault_live_for_test(screen,LiveFault::present_loss);screen.show();
  require(FrameAccess::viewport(screen)==lease&&live_stats(screen).cpu_composites==0,
          "exact captured revision survives present loss without replay");
 } else if(name=="clear-present-loss" || name=="resize-present-loss") {
  if(name=="clear-present-loss"){screen.clear();cpu.clear();}
  else {screen.resize(19,13);SDL_SyncWindow(w);}
  fault_live_for_test(screen,LiveFault::present_loss);screen.show();
 } else if(name.starts_with("expose-clear-throw") || name=="expose-resize-throw") {
  if(!name.ends_with("unretained")) {
   FrameAccess::capture(screen,true);auto prior=FrameAccess::viewport(screen);
   require(prior&&std::any_of(prior->pixels.begin(),prior->pixels.end(),[](auto p){return p!=0;}),"real retained nonblank snapshot before failed clear");
  }
  if(name.starts_with("expose-clear-throw")){screen.clear();cpu.clear();}
  else {screen.resize(19,13);SDL_SyncWindow(w);}
  fault_live_for_test(screen,LiveFault::encode_exception);
  require(screen.get_surface()!=nullptr,"expose uses recovered clear surface");screen.show();
 } else if(name.find("expose-")!=std::string::npos) {
  fault_live_for_test(screen,name=="expose-wait"?LiveFault::snapshot_wait:LiveFault::snapshot_exception);
  try{require(screen.get_surface()!=nullptr,"exposed recovery pixels");}
  catch(const std::exception &error){threw=name.starts_with("forced")&&std::string(error.what()).starts_with("GPU live");if(!threw)throw;}
  if(!threw)screen.show();
 } else {
  tile.geo.x=reference.geo.x=2;tile.geo.y=reference.geo.y=1;tile.need_crop=reference.need_crop=true;
  tile.publish(1);reference.publish(1);require(tile.set_blit("XOR")&&reference.set_blit("XOR"),"CPU history operator");
  fault_live_for_test(screen,name=="base-wait"?LiveFault::base_wait:LiveFault::base_exception);
  try{screen.blit_layers();}
  catch(const std::exception &error){threw=name.starts_with("forced")&&std::string(error.what()).starts_with("GPU live");if(!threw)throw;}
  if(!threw){cpu.clear();cpu.blit_layers();screen.show();}
 }
 Json result;
 if(name.starts_with("forced")) {
  require(threw,"forced observation fault is explicit");
  result=Json::Object{{"case",name},{"explicitError",true}};
 } else {
  require(!threw,"auto observation recovered");
  auto actual=capture_live(screen);require(bool(actual),"current recovered observation");
  std::vector<std::uint32_t> expected;
  if(name=="resize-present-loss" || name=="expose-resize-throw")expected.resize(19*13);
  else {auto *p=static_cast<std::uint32_t*>(cpu.get_surface());expected.assign(p,p+cpu.geo.w*cpu.geo.h);}
  require(actual->pixels==expected,"observation recovery matches independent CPU");
  const auto stats=live_stats(screen);
  require(stats.cpu_device,"observation fault actually retired GPU ownership");
  const bool lost_base=name.starts_with("base-")||name.ends_with("unretained");
  require(stats.costs.warnings==unsigned(lost_base)&&stats.costs.resets==unsigned(lost_base),"observation loss policy");
  check_window(w,actual);
  result=Json::Object{{"case",name},{"width",int(screen.geo.w)},{"height",int(screen.geo.h)},
      {"reason",stats.reason},{"warnings",std::int64_t(stats.costs.warnings)},{"resets",std::int64_t(stats.costs.resets)},
      {"actual",freej_gpu_test::pixels(actual->pixels.data(),screen.geo.w,screen.geo.h,screen.geo.w*4)},
      {"expected",freej_gpu_test::pixels(expected.data(),screen.geo.w,screen.geo.h,screen.geo.w*4)}};
 }
 std::cout<<"FALLBACK_CONTROL_END "<<name<<std::endl;return result;
}
Json run_case(const std::string &name,const std::filesystem::path &destination,bool no_bridge=false,bool inject=true) {
 std::cout<<"FALLBACK_CASE "<<name<<std::endl;
 if(!no_bridge){if(name.starts_with("auto"))enable_auto_live_for_test();else enable_live();}
 if(name=="auto-claim")claim_fault_for_test();
 Stateful filter,reference_filter;
 Context context;context.clear_all=false;context.poll_events=true;
 auto *screen=new SdlScreen;require(screen->init(17,11,32)&&context.add_screen(screen),"context viewport");
 auto *w=window();const auto window_id=SDL_GetWindowID(w);
 auto *controller=new CounterController;require(context.register_controller(controller),"real controller registration");
 controller->active=true;
 require(context.js->open_show((std::filesystem::path(__FILE__).parent_path()/"clock.js").c_str())!=0,"actual JS show callback");
 context.show_soundtrack=std::make_unique<freej_edit::ShowSoundtrack>(destination/"audio.wav",0,freej_edit::Rational(0),freej_edit::Rational(0));
 Plain bottom(1,17,11),middle(2,7,5),top(3,3,3);
 require(screen->add_layer(&bottom)&&screen->add_layer(&middle)&&screen->add_layer(&top),"live stack");
 require(filter.apply(&middle),"actual stateful filter");
 SdlScreen cpu(true);require(cpu.init(17,11,32),"independent CPU viewport");
 Plain cbottom(1,17,11),cmiddle(2,7,5),ctop(3,3,3);
 require(cpu.add_layer(&cbottom)&&cpu.add_layer(&cmiddle)&&cpu.add_layer(&ctop),"CPU oracle stack");
 require(reference_filter.apply(&cmiddle),"independent stateful filter");
 struct Cleanup {std::function<void()> run;~Cleanup(){run();}} cleanup{[&]{
  if(screen)screen->reset();cpu.reset();
 }};
 const bool snapshot_case=name.find("snapshot-")!=std::string::npos;
 if(snapshot_case)require(screen->add_encoder(new LeaseEncoder),"real encoder before snapshot fault");
 audio_calls=0;audio_first.clear();audio_sizes.clear();
 Json::Array frames;
 std::shared_ptr<int> picture_owner;
 bool forced_failed=false;
 for(unsigned tick=0;tick<9;++tick) {
  const bool unsupported=((tick==2||tick==3) && name!="auto-allocation" && name!="auto-loss-gpu" &&
      name!="auto-present-loss" && name!="auto-readback" && !snapshot_case) || (tick==4&&name=="auto-picture") ||
      (tick==4&&name=="auto-cpu-throw");
  const char *mode=unsupported?"XOR":"SDL";
  require(middle.set_blit(mode)&&cmiddle.set_blit(mode)&&bottom.set_blit("SDL")&&cbottom.set_blit("SDL")&&
          top.set_blit("SRCALPHA")&&ctop.set_blit("SRCALPHA"),"operator sequence");
  if(tick==2 && name=="auto-allocation"){screen->resize(25,15);cpu.resize(25,15);}
  if(tick==5 && name!="auto-allocation"){screen->resize(19,13);cpu.resize(19,13);}
  SDL_SyncWindow(w);SDL_PumpEvents();
  // Offscreen CPU viewport resize is deliberately explicit.
  if(cpu.geo.w!=screen->geo.w || cpu.geo.h!=screen->geo.h){
   SDL_DestroySurface(cpu.sdl_screen);cpu.geo=screen->geo;
   cpu.sdl_screen=SDL_CreateSurface(cpu.geo.w,cpu.geo.h,SDL_PIXELFORMAT_ARGB8888);cpu.clear();
  }
  for(auto *p:{&bottom,&cbottom})p->active=tick==0||tick==2;
  for(auto *p:{&middle,&cmiddle}){p->geo.x=int(tick%5);p->geo.y=int(tick%3);p->need_crop=true;}
  for(auto *p:{&top,&ctop}){p->geo.x=7+int(tick%3);p->geo.y=5;p->need_crop=true;}
  bottom.publish(tick);middle.publish(tick);top.publish(tick);
  cbottom.publish(tick);cmiddle.publish(tick);ctop.publish(tick);
  context.clear_all=tick==0;
  bool reset_expected=(name=="auto-loss-gpu" || name=="auto-present-loss" || name=="auto-readback")&&tick==4;
  if(tick==0||reset_expected)cpu.clear();
  if((tick==2||tick==4) && name=="auto-picture"){
   picture_owner=std::make_shared<int>(1);
   std::vector<std::uint32_t> pixels(screen->geo.w*screen->geo.h,0x3173b9e5);pixels[0]=0x00ff1133;
   require(screen->picture_frame(pixels,screen->geo.w,screen->geo.h,picture_owner.get(),picture_owner)&&
           cpu.picture_frame(pixels,cpu.geo.w,cpu.geo.h,picture_owner.get(),picture_owner),"mixed Picture override");
  }
  if(tick==3||tick==5)picture_owner.reset();
  cpu.blit_layers();
  std::vector<std::uint32_t> expected(static_cast<std::uint32_t*>(cpu.get_surface()),
      static_cast<std::uint32_t*>(cpu.get_surface())+cpu.geo.w*cpu.geo.h);
  if(tick==4 && name=="auto-cpu-throw"){cpu_throws=0;middle.current_blit->fun=throwing_cpu_operator;}
  const auto old_encoder_lease=FrameAccess::viewport(*screen);
  if(!no_bridge&&inject){
   if(tick==2 && name=="auto-allocation")fault_live_for_test(*screen,LiveFault::allocation);
   if(tick==4 && (name=="auto-submit"||name=="forced-submit"))fault_live_for_test(*screen,LiveFault::submit);
   if(tick==4 && (name=="auto-loss"||name=="auto-loss-gpu"))fault_live_for_test(*screen,LiveFault::loss);
   if(tick==4 && (name=="auto-present"||name=="forced-present"))fault_live_for_test(*screen,LiveFault::present);
   if(tick==4 && name=="auto-present-loss")fault_live_for_test(*screen,LiveFault::present_loss);
   if(tick==4 && name=="auto-readback")fault_live_for_test(*screen,LiveFault::present_readback);
   if(tick==4 && name=="auto-picture")fault_live_for_test(*screen,LiveFault::present_loss);
   if(tick==4 && name=="vulkan-pressure")fault_live_for_test(*screen,LiveFault::pressure);
   if(tick==4 && name=="vulkan-budget")fault_live_for_test(*screen,LiveFault::budget);
   if(tick==4 && (name=="auto-encode"||name=="forced-encode"))fault_live_for_test(*screen,LiveFault::encode_exception);
   if(tick==4 && (name=="auto-present-throw"||name=="forced-present-throw"))fault_live_for_test(*screen,LiveFault::present_exception);
   if(tick==4 && (name=="auto-snapshot-wait"||name=="forced-snapshot-wait"))fault_live_for_test(*screen,LiveFault::snapshot_wait);
   if(tick==4 && (name=="auto-snapshot-throw"||name=="forced-snapshot-throw"))fault_live_for_test(*screen,LiveFault::snapshot_exception);
   if(tick==4 && name=="auto-mutable"){
    screen->get_surface();fault_live_for_test(*screen,LiveFault::loss);
   }
   if(tick==4 && name=="auto-submit"){
    static std::vector<std::uint32_t> changed(35,0xffeeeeee);
    after_freeze_for_test(*screen,[&]{middle.buffer=changed.data();middle.geo.x=1000;});
   }
  }
  try{context.cafudda(0.0);}
  catch(const std::exception &error){
   const bool cpu_failure=name=="auto-cpu-throw"&&std::string(error.what())=="CPU_CALLBACK_THROW"&&cpu_throws==1;
   require((cpu_failure || (name.starts_with("forced")&&std::string(error.what()).starts_with("GPU live")))&&tick==4,"forced failure is explicit");
   require(context.show_frame==tick && filter.calls==tick+1 && audio_calls==tick,"forced failure never double advances");
   if(snapshot_case)require(FrameAccess::viewport(*screen)==old_encoder_lease&&old_encoder_lease,
       "failed forced capture preserves the old lease with an explicit error");
   forced_failed=true;std::cout<<"FALLBACK_FORCED_ERROR "<<name<<" "<<error.what()<<std::endl;break;
  }
  auto stats=live_stats(*screen);
  require(stats.presents>0,"actual GPU presentation required");
  require(context.show_frame==tick+1 && filter.calls==tick+1 && reference_filter.calls==tick+1,"one tick and stateful filter call");
  require(controller->calls==tick+1,"controller routing survives transition");
  require(audio_calls==tick+1 && context.show_soundtrack && audio_sizes.back()==1920*4 &&
          audio_first.back()==float((tick+1)*1000)/32768.f,"actual queued audio frame matches show tick");
  auto actual=capture_live(*screen);require(actual && actual->pixels==expected,"same frozen frame matches independent CPU");
  const auto deadline=SDL_GetTicks()+5000;
  while(live_stats(*screen).presented_frame!=tick+1 && SDL_GetTicks()<deadline){SDL_PumpEvents();screen->show();}
  stats=live_stats(*screen);
  require(stats.frames==tick+1 && stats.presented_frame==tick+1,"presented frame IDs advance exactly once");
  require(SDL_GetWindowID(w)==window_id,"same window identity");
  check_window(w,actual);
  if(snapshot_case){auto observed=FrameAccess::viewport(*screen);require(observed&&observed->pixels==expected&&
      observed!=old_encoder_lease&&observed->timestamp==actual->timestamp,"encoder sees current recovered generation");}
  if(tick==2 && name=="auto-allocation")
   require(stats.reason=="target-allocation"&&stats.cpu_composites==1&&stats.cpu_device,
       "allocation refusal must retire the automatic output");
  if(tick==4 && name=="auto-submit"){
   require(stats.reason=="submission-aborted","actual submit injection reached");
   require(stats.cpu_device,"failed submission must retire the automatic output");
  }
  if((tick>2&&name=="auto-allocation") || (tick>4&&name=="auto-submit"))
   require(stats.cpu_device&&stats.reason=="cpu-device","automatic output remains CPU for this viewport");
  if(tick==4 && name=="vulkan-pressure")require(stats.reason=="queue-full"&&!stats.cpu_device,"pressure selects CPU before mutation");
  if(tick==4 && name=="vulkan-budget")require(stats.reason=="byte-budget"&&stats.cpu_device,"persistent pressure releases GPU claim safely");
  if(tick==4 && name=="auto-encode")require(stats.reason=="device-exception"&&stats.cpu_device&&stats.costs.warnings==0,"encoding exception injection reached");
  if(tick==4 && name=="auto-present-throw")require(stats.reason=="present-exception"&&stats.cpu_device&&stats.costs.warnings==0,"present exception retains committed content");
  if(tick==4 && name=="auto-snapshot-wait")require(stats.reason=="snapshot-failure"&&stats.cpu_device&&stats.costs.warnings==0,"readback failure publishes recovered encoder pixels");
  if(tick==4 && name=="auto-snapshot-throw")require(stats.reason=="snapshot-exception"&&stats.cpu_device&&stats.costs.warnings==0,"readback exception publishes recovered encoder pixels");
  if(tick==4 && name=="auto-present")require(stats.reason=="present-failure"&&stats.cpu_device,"actual present injection reached");
  if(tick==0 && name=="auto-claim")require(stats.cpu_device&&stats.transitions==2,"actual claim injection reached");
  if(name=="auto-startup")require(stats.cpu_device&&stats.transitions==2&&stats.reason=="cpu-device"&&!live_failed(),
      "qualified auto startup stays CPU without fatal status or repeated transitions");
  if(tick==4 && name=="auto-mutable")require(stats.cpu_device&&stats.reason=="device-cpu-upload","mutable upload fault reached");
  if(tick==4 && name=="auto-loss")require(stats.cpu_device&&stats.reason=="device-loss"&&stats.costs.warnings==0&&stats.costs.resets==0,"CPU seeded history survives loss");
  if(tick==4 && (name=="auto-loss-gpu"||name=="auto-present-loss"||name=="auto-readback"))
   require(stats.costs.warnings==1&&stats.costs.resets==1,"one visible complete-loss reset");
  if(tick>=2 && name=="auto-picture")require(stats.costs.warnings==0,"known CPU snapshot restores history without reset");
  frames.emplace_back(Json::Object{{"tick",int(tick)},{"filterCalls",int(filter.calls)},{"audioCalls",int(audio_calls)},
    {"width",int(screen->geo.w)},{"height",int(screen->geo.h)},
    {"actual",freej_gpu_test::pixels(actual->pixels.data(),screen->geo.w,screen->geo.h,screen->geo.w*4)},
    {"expected",freej_gpu_test::pixels(expected.data(),screen->geo.w,screen->geo.h,screen->geo.w*4)},
    {"controllerCalls",int(controller->calls)},{"frame",std::int64_t(stats.frames)},{"presented",std::int64_t(stats.presented_frame)},
    {"cpuDevice",stats.cpu_device},{"reason",stats.reason},{"transitions",std::int64_t(stats.transitions)},{"warnings",std::int64_t(stats.costs.warnings)},{"resets",std::int64_t(stats.costs.resets)}});
 }
 require(!(name.starts_with("forced")||name=="auto-cpu-throw") || forced_failed,"forced fault was reached");
 context.quit=true;
 screen->reset();screen->rem();context.screen=nullptr;
 DeviceOwner::cancel_dispatch_for_test(true);
 // Native cleanup must not depend on cancellable admission dispatch.
 delete screen;screen=nullptr;
 DeviceOwner::cancel_dispatch_for_test(false);
 std::cout<<"FALLBACK_CASE_END "<<name<<std::endl;
 return Json::Object{{"case",name},{"forcedError",forced_failed},{"frames",frames},
   {"filterCalls",int(filter.calls)},{"audioCalls",int(audio_calls)},{"showFrame",std::int64_t(context.show_frame)}};
}
}
int main(int argc,char **argv)try{
 require(argc==4,"fallback arguments");const std::filesystem::path destination=argv[1];
 std::filesystem::create_directories(destination);wave(destination/"audio.wav");
 Json::Array results;
 if(std::string(argv[3])=="no-bridge")results.push_back(run_case("vulkan-mixed",destination,true));
 else if(std::string(argv[3])=="no-fault")results.push_back(run_case("auto-submit",destination,false,false));
 else if(std::string(argv[3])=="no-exception")results.push_back(run_case("auto-encode",destination,false,false));
 else if(std::string(argv[3])=="startup"){
  enable_auto_live_for_test();
  const auto absent=destination/"missing-vulkan-loader.so";require(!std::filesystem::exists(absent),"real missing loader");
  require(SDL_SetHintWithPriority(SDL_HINT_VULKAN_LIBRARY,absent.c_str(),SDL_HINT_OVERRIDE),"missing loader hint after qualification");
  results.push_back(run_case("auto-startup",destination));
  require(!live_failed(),"qualified auto loader failure is not fatal");
  enable_live();
  {SdlScreen forced;require(!forced.init(17,11,32)&&live_failed(),"forced missing loader fails before playback");}
  int count=0;auto **all=SDL_GetWindows(&count);SDL_free(all);require(count==0,"startup failures leave no window");
  SDL_ResetHint(SDL_HINT_VULKAN_LIBRARY);
  std::cout<<"FALLBACK_STARTUP auto CPU playback and forced pre-playback error passed"<<std::endl;
 }
 else for(const char *name:{"vulkan-mixed","auto-allocation","auto-submit","auto-present","auto-claim",
                            "auto-loss","auto-loss-gpu","auto-present-loss","auto-readback","auto-picture","auto-mutable","vulkan-pressure","vulkan-budget","forced-submit","forced-present",
                            "auto-encode","auto-present-throw","auto-snapshot-wait","auto-snapshot-throw",
                            "forced-encode","forced-present-throw","forced-snapshot-wait","forced-snapshot-throw","auto-cpu-throw"})
  results.push_back(run_case(name,destination));
 if(std::string(argv[3])=="normal"){
  recording_control(destination);
  scratch_control();claim_control();Json::Array controls;
  for(const char *name:{"encoder-present-loss","clear-present-loss","resize-present-loss","expose-wait","expose-throw",
                       "expose-clear-throw","expose-clear-throw-unretained","expose-resize-throw","base-wait","base-throw","forced-expose-throw","forced-base-throw"})
   controls.push_back(observation_control(name));
  std::ofstream(destination/"controls.json")<<Json(controls).dump()<<"\n";
 }
 std::ofstream(destination/"trace.json")<<Json(results).dump()<<"\n";
 std::cout<<"gpu-fallback real callback/filter/audio/frame controls passed\n";return 0;
}catch(const std::exception&e){DeviceOwner::cancel_dispatch_for_test(false);std::cerr<<e.what()<<"\n";return 1;}
