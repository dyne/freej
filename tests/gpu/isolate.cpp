#include "gpu/live.h"
#include "gpu/replay.h"
#include "replay_fixture.h"
#include "editor/show.h"
#include <sdl_screen.h>
#include <sdl_controller.h>
#include <context.h>
#include <jsparser.h>
#include <video_encoder.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <dlfcn.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cstring>
using namespace freej_gpu;
using freej_gpu_test::require;
using freej_gpu_test::Json;
namespace {unsigned audio_calls=0;std::vector<float> audio_first;}
extern "C" bool SDLCALL SDL_PutAudioStreamData(SDL_AudioStream *stream,const void *data,int bytes){
  using Put=bool(SDLCALL*)(SDL_AudioStream*,const void*,int);
  static auto real=reinterpret_cast<Put>(dlsym(RTLD_NEXT,"SDL_PutAudioStreamData"));
  if(!real)return false;const bool ok=real(stream,data,bytes);
  if(ok){require(bytes==1920*4,"one actual audio frame");float f=0;std::memcpy(&f,data,4);audio_first.push_back(f);++audio_calls;}return ok;
}
namespace {
void wave(const std::filesystem::path &path){
  std::ofstream out(path,std::ios::binary);
  auto u16=[&](unsigned n){out.put(char(n));out.put(char(n>>8));};auto u32=[&](unsigned n){u16(n&65535);u16(n>>16);};
  out.write("RIFF",4);u32(36+48000*2);out.write("WAVEfmt ",8);u32(16);u16(1);u16(1);u32(48000);u32(96000);u16(2);u16(16);out.write("data",4);u32(96000);
  for(unsigned n=0;n<48000;++n)u16((n/1920+1)*1000);
}
struct Raster:Layer{
  std::vector<std::uint32_t> pixels;
  Raster(unsigned w,unsigned h):pixels(w*h){geo.init(w,h,32);opened=true;type=Layer::VIDEOLAYER;}
  void *feed() override{throw std::logic_error("source replayed during output isolation");}
  void publish(){publish_frame(pixels.data());}
};
struct Input:SdlController{
  std::vector<SDL_WindowID> keys,closes;unsigned polls=0;
  int poll()override{++polls;poll_sdlevents(SDL_EVENT_KEY_DOWN,SDL_EVENT_KEY_UP);poll_sdlevents(SDL_EVENT_WINDOW_CLOSE_REQUESTED,SDL_EVENT_WINDOW_CLOSE_REQUESTED);return 0;}
  int dispatch()override{
    if(event.type==SDL_EVENT_KEY_DOWN){keys.push_back(event.key.windowID);return 1;}
    if(event.type==SDL_EVENT_WINDOW_CLOSE_REQUESTED){closes.push_back(event.window.windowID);return 1;}return 0;
  }
};
struct Encoder:VideoEncoder{
  bool init(ViewPort *value)override{screen=value;use_audio=false;return configure_frame(value->geo.w,value->geo.h,value->geo.w,value->geo.h,0,0);}
  int encode_frame()override{return 0;}
};
SDL_Window *new_window(SDL_Window *other){int n=0;auto **all=SDL_GetWindows(&n);SDL_Window *found=nullptr;for(int i=0;i<n;++i)if(all[i]!=other)found=all[i];SDL_free(all);require(found,"actual live window");return found;}
void ppm(const std::filesystem::path &p,unsigned w,unsigned h,const std::vector<std::uint32_t>&pixels){std::ofstream out(p,std::ios::binary);out<<"P6\n"<<w<<' '<<h<<"\n255\n";for(auto v:pixels){char rgb[]={char(v>>16),char(v>>8),char(v)};out.write(rgb,3);}}
std::vector<std::uint32_t> visible(SDL_Window *w,unsigned width,unsigned height){
  auto props=SDL_GetWindowProperties(w);auto *d=static_cast<Display*>(SDL_GetPointerProperty(props,SDL_PROP_WINDOW_X11_DISPLAY_POINTER,nullptr));auto id=SDL_GetNumberProperty(props,SDL_PROP_WINDOW_X11_WINDOW_NUMBER,0);
  require(d&&id,"X11 identity");XSync(d,False);auto *im=XGetImage(d,id,0,0,width,height,AllPlanes,ZPixmap);require(im,"simultaneous window image");
  std::vector<std::uint32_t> result(width*height);for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x)result[y*width+x]=XGetPixel(im,x,y)&0xffffff;XDestroyImage(im);return result;
}
struct View {
  SdlScreen *screen=nullptr;SDL_Window *window=nullptr;
  unsigned width,height;Raster background,caption;freej_engine::FrameLease expected;
  View(unsigned w,unsigned h,SDL_Surface *text):width(w),height(h),background(w,h),caption(text->w,text->h){
    for(unsigned y=0;y<h;++y)for(unsigned x=0;x<w;++x)background.pixels[y*w+x]=0xff000000|(((x/31+y/29)%2)?0x234567:0x9abcde);
    background.pixels.front()=0xffff0000;background.pixels[w-1]=0xff00ff00;background.pixels[(h-1)*w]=0xff0000ff;background.pixels.back()=0xffffff00;
    for(int y=0;y<text->h;++y)std::memcpy(caption.pixels.data()+y*text->w,static_cast<char*>(text->pixels)+y*text->pitch,text->w*4);
    caption.geo.x=17;caption.geo.y=39;
  }
  void open(Context &context,SDL_Window *other,int x){
    screen=new SdlScreen;require(screen->init(width,height,32)&&context.add_screen(screen),"register live output");window=new_window(other);
    SDL_SetWindowPosition(window,x,0);SDL_SyncWindow(window);
    require(screen->add_layer(&background)&&screen->add_layer(&caption)&&background.set_blit("SDL")&&caption.set_blit("SRCALPHA"),"independent source ownership");background.publish();caption.publish();expected={};
  }
  void oracle(bool clear){CanvasInput in;in.width=width;in.height=height;in.clear=clear;in.draws=freeze_layers(*screen,1,true);
    auto base=expected;if(clear||!base||base->layout.width!=width||base->layout.height!=height)base={};expected=replay_cpu(in,base);}
  void close(){if(!screen)return;screen->reset();screen->rem();delete screen;screen=nullptr;window=nullptr;}
};
void capture(View &view,const std::filesystem::path &stem){
  auto frame=capture_live(*view.screen);require(frame&&frame->pixels==view.expected->pixels,"CPU GPU logical exact");
  std::vector<std::uint32_t> got;const auto deadline=SDL_GetTicks()+5000;bool matches=false;
  do{view.screen->show();SDL_PumpEvents();got=visible(view.window,view.width,view.height);matches=true;for(std::size_t n=0;n<got.size();++n)if(got[n]!=(frame->pixels[n]&0xffffff)){matches=false;break;}}
  while(!matches&&SDL_GetTicks()<deadline);require(matches,"actual simultaneous window exact");
  for(auto [suffix,pixels]:{std::pair{"cpu",&view.expected->pixels},std::pair{"gpu",&frame->pixels}}){
    std::ofstream raw(stem.string()+"-"+suffix+".argb",std::ios::binary);raw.write(reinterpret_cast<const char*>(pixels->data()),pixels->size()*4);ppm(stem.string()+"-"+suffix+".ppm",view.width,view.height,*pixels);
  }ppm(stem.string()+"-window.ppm",view.width,view.height,got);
}
void capture_pair(View &a,View &b,const std::filesystem::path &stem){
  auto props=SDL_GetWindowProperties(a.window);auto *d=static_cast<Display*>(SDL_GetPointerProperty(props,SDL_PROP_WINDOW_X11_DISPLAY_POINTER,nullptr));
  require(d,"paired desktop identity");XSync(d,False);auto *image=XGetImage(d,DefaultRootWindow(d),0,0,2000,1280,AllPlanes,ZPixmap);require(image,"simultaneous two-window desktop capture");
  std::vector<std::uint32_t> pixels(2000*1280);
  for(unsigned y=0;y<1280;++y)for(unsigned x=0;x<2000;++x)pixels[y*2000+x]=XGetPixel(image,x,y)&0xffffff;
  XDestroyImage(image);
  for(unsigned y=0;y<a.height;++y)for(unsigned x=0;x<a.width;++x)require(pixels[y*2000+x]==(a.expected->pixels[y*a.width+x]&0xffffff),"landscape actual desktop placement");
  for(unsigned y=0;y<b.height;++y)for(unsigned x=0;x<b.width;++x)require(pixels[y*2000+1280+x]==(b.expected->pixels[y*b.width+x]&0xffffff),"portrait actual desktop placement");
  ppm(stem,2000,1280,pixels);
}
void push_key(SDL_WindowID id){SDL_Event event{};event.type=SDL_EVENT_KEY_DOWN;event.key.windowID=id;event.key.key=SDLK_SPACE;require(SDL_PushEvent(&event),"inject actual window key");}
void run(const std::filesystem::path &dest,const char *font_path,int scale,bool bridge){
  if(bridge)enable_auto_live_for_test();
  require(TTF_Init(),"TTF init");auto *font=TTF_OpenFont(font_path,24.f*scale/100);require(font,"font open");
  auto *text=TTF_RenderText_Blended(font,"FreeJ GPU  Aa 0123",0,SDL_Color{255,240,170,255});require(text,"font raster");auto *native=SDL_ConvertSurface(text,SDL_PIXELFORMAT_ARGB8888);require(native,"native font");
  Context context;context.clear_all=false;context.poll_events=true;
  View a(1280,720,native),b(720,1280,native);SDL_DestroySurface(native);SDL_DestroySurface(text);TTF_CloseFont(font);
  a.open(context,nullptr,0);b.open(context,a.window,1280);
  struct Cleanup{View &a,&b;~Cleanup(){b.close();a.close();}} cleanup{a,b};
  auto *input=new Input;require(context.register_controller(input),"real input registration");input->active=true;
  require(context.js->open_show((std::filesystem::path(__FILE__).parent_path()/"clock.js").c_str())!=0,"actual show callback");
  wave(dest/"audio.wav");context.show_soundtrack=std::make_unique<freej_edit::ShowSoundtrack>(dest/"audio.wav",0,freej_edit::Rational(0),freej_edit::Rational(0));
  audio_calls=0;audio_first.clear();Json::Array trace;
  std::uint64_t held_serial=0,held_presents=0,old_identity=0;SDL_WindowID old_window=0;
  Json::Array lifecycle;
  for(unsigned tick=0;tick<15;++tick){
    a.background.pixels[10*a.background.geo.w+10]=0xff000000|((tick+1)*0x070b0d);
    a.background.publish();
    if(b.screen){b.background.pixels[10*b.background.geo.w+10]=0xff000000|((tick+1)*0x0d0b07);b.background.publish();}
    if(tick==3)b.screen->clear();
    if(tick==4){b.screen->resize(719,1279);b.width=719;b.height=1279;SDL_SyncWindow(b.window);}
    if(tick==5){b.screen->resize(720,1280);b.width=720;b.height=1280;SDL_SyncWindow(b.window);}
    if(tick==1)hold_live_output_for_test(*b.screen,true);
    if(tick==4){require(SDL_MinimizeWindow(b.window),"minimize request");SDL_SyncWindow(b.window);SDL_PumpEvents();require(SDL_GetWindowFlags(b.window)&SDL_WINDOW_MINIMIZED,"actual minimize");}
    if(tick==5){require(SDL_RestoreWindow(b.window),"restore request");SDL_SyncWindow(b.window);SDL_PumpEvents();require(!(SDL_GetWindowFlags(b.window)&SDL_WINDOW_MINIMIZED),"actual restore");}
    if(tick==6)hold_live_output_for_test(*b.screen,false);
    if(tick==7){hold_live_output_for_test(*b.screen,true);old_identity=live_stats(*b.screen).output_identity;old_window=SDL_GetWindowID(b.window);SDL_Event event{};event.type=SDL_EVENT_WINDOW_CLOSE_REQUESTED;event.window.windowID=old_window;require(SDL_PushEvent(&event),"hot-close request");}
    if(tick==8){require(input->closes.size()==1&&input->closes[0]==old_window,"actual close event routed");const auto start=SDL_GetPerformanceCounter();b.close();
      lifecycle.emplace_back(Json::Object{{"operation","hot-close held output"},{"durationNs",std::int64_t((SDL_GetPerformanceCounter()-start)*1000000000/SDL_GetPerformanceFrequency())}});}
    if(tick==9){b.open(context,a.window,1280);b.background.pixels[10*b.background.geo.w+10]=0xff000000|((tick+1)*0x0d0b07);b.background.publish();require(SDL_GetWindowID(b.window)!=old_window&&live_stats(*b.screen).output_identity!=old_identity,"reopened lifetime isolation");}
    if(tick==10)fault_live_for_test(*b.screen,LiveFault::present);
    if(tick==11){b.close();b.open(context,a.window,1280);}
    if(tick==12){
      // Capture every surviving revision before deliberate device-wide loss.
      require(live_stats(*a.screen).device_epoch==live_stats(*b.screen).device_epoch&&!live_stats(*a.screen).cpu_device&&!live_stats(*b.screen).cpu_device,"both GPU siblings before device loss");
      require(a.screen->add_encoder(new Encoder)&&b.screen->add_encoder(new Encoder),"real retained encoder snapshots on both GPU outputs");
      fault_live_for_test(*a.screen,LiveFault::present_loss);
    }
    auto before=live_stats(*a.screen);const auto key_count=input->keys.size();push_key(SDL_GetWindowID(a.window));if(b.screen)push_key(SDL_GetWindowID(b.window));
    a.oracle(tick==0);if(b.screen)b.oracle(tick==0||tick==3||tick==4||tick==5||tick==9);
    const auto started=SDL_GetPerformanceCounter();context.cafudda(0.0);const auto elapsed=SDL_GetPerformanceCounter()-started;
    require(context.show_frame==tick+1&&input->polls==tick+1,"one real frame and controller poll");
    require(audio_calls==tick+1&&audio_first.back()==float((tick+1)*1000)/32768.f,"one queued audio frame matches tick");
    const auto sa=live_stats(*a.screen);require(sa.presents>0,"actual GPU presentation required");
    require(sa.presents>before.presents,"surviving output continues presents");
    require(input->keys.size()==key_count+1+bool(b.screen)&&input->keys[key_count]==SDL_GetWindowID(a.window)&&
      (!b.screen||input->keys[key_count+1]==SDL_GetWindowID(b.window)),"window input remains responsive and routed exactly once");
    Json::Object row{{"tick",int(tick)},{"showFrame",std::int64_t(context.show_frame)},{"audioCalls",int(audio_calls)},{"inputPolls",int(input->polls)},
      {"audioFirst",double(audio_first.back())},{"audioBytes",1920*4},{"keyCount",std::int64_t(input->keys.size())},{"aWindow",int(SDL_GetWindowID(a.window))},
      {"durationNs",std::int64_t(elapsed*1000000000/SDL_GetPerformanceFrequency())},{"aFrames",std::int64_t(sa.frames)},{"aPresented",std::int64_t(sa.presented_frame)},{"aPresents",std::int64_t(sa.presents)},{"aCPU",sa.cpu_device}};
    if(b.screen){auto sb=live_stats(*b.screen);row["bWindow"]=int(SDL_GetWindowID(b.window));row["bPresents"]=std::int64_t(sb.presents);row["bFrames"]=std::int64_t(sb.frames);row["bSerial"]=std::int64_t(sb.committed_serial);row["bReason"]=sb.reason;row["bCPU"]=sb.cpu_device;
      if(tick==1){held_serial=sb.committed_serial;held_presents=sb.presents;}
      row["heldSignals"]=std::int64_t(sb.held_signals);
      if(tick>=2&&tick<=5){require(sb.reason=="output-busy"&&sb.committed_serial==held_serial&&sb.presents==held_presents&&sb.cpu_composites==0&&sb.held_signals>0,"held output drops without CPU history wait");}
      if(tick==6)require(sb.committed_serial!=held_serial&&sb.presents>held_presents&&sb.presented_frame==7,"released output resumes current frame");
      if(tick==10)require(sb.cpu_device&&!sa.cpu_device,"window failure stays local");
      if(tick==13)require(sa.cpu_device&&sb.cpu_device&&sa.costs.warnings==0&&sb.costs.warnings==0,"device loss preserves captured siblings");
    }
    trace.emplace_back(std::move(row));
    if(tick==3)capture(a,dest/"tick-3-busy-survivor");
    if(tick==0||tick==6||tick==9||tick==11||tick==14){capture(a,dest/("tick-"+std::to_string(tick)+"-landscape"));if(b.screen)capture(b,dest/("tick-"+std::to_string(tick)+"-portrait"));
      if(tick==0||tick==6)capture_pair(a,b,dest/("tick-"+std::to_string(tick)+"-both-windows.ppm"));}
  }
  std::ofstream out(dest/"trace.json");out<<Json(trace).dump()<<'\n';
  std::ofstream release(dest/"lifecycle.json");release<<Json(lifecycle).dump()<<'\n';
  b.close();a.close();TTF_Quit();
}
void forced_pressure(){
  enable_live();
  {
    SdlScreen large,small;
    require(large.init(3840,2160,32)&&small.init(1280,720,32),"pressure windows");
    for(unsigned tick=1;tick<=4;++tick){
      for(auto *screen:{&large,&small}){
        screen->blit_layers();screen->show();
        const auto stats=live_stats(*screen);
        require(stats.presents==tick && stats.fatal.empty() && !stats.costs.warnings && !stats.costs.resets,
          "shared pressure lost a presentation or history");
      }
      // Isolate byte pressure from latency on machines with slow presentation.
      live_resources_for_test(large,true);
    }
    require(!live_stats(large).cpu_device && live_stats(small).cpu_device,"late sibling pressure stays local");
    require(!live_resources_for_test(large,false).downloads,"display-only pressure downloaded history");
  }
  {
    SdlScreen wide;require(wide.init(4096,2160,32),"oversized observation window");
    wide.clear();
    auto *pixels=static_cast<std::uint32_t*>(wide.get_surface());
    require(pixels && !pixels[0] && !pixels[4096*2160-1],"oversized clear observation");
    pixels[0]=0xff368925;
    wide.blit_layers();wide.show();
    auto stats=live_stats(wide);
    require(stats.cpu_device && stats.presents==1 && stats.fatal.empty() && !stats.costs.warnings &&
      static_cast<std::uint32_t*>(wide.get_surface())[0]==0xff368925,"forced observation pressure lost CPU pixels");
  }
}
void consumer_pressure(const std::filesystem::path &dest){
  Context context;context.clear_all=false;context.poll_events=false;
  auto *text=SDL_CreateSurface(1,1,SDL_PIXELFORMAT_ARGB8888);require(text,"consumer fixture");
  SDL_FillSurfaceRect(text,nullptr,0xffffffff);
  View a(80,60,text),b(60,80,text);SDL_DestroySurface(text);
  a.open(context,nullptr,0);b.open(context,a.window,100);
  struct Cleanup{View &a,&b;~Cleanup(){b.close();a.close();}} cleanup{a,b};
  for(unsigned tick=0;tick<3;++tick){
    if(tick==1)hold_live_output_for_test(*b.screen,true);
    b.background.pixels[10*b.width+10]=0xff000000|((tick+1)*0x173b29);b.background.publish();
    a.oracle(tick==0);b.oracle(tick==0);
    if(tick==0){a.screen->clear();b.screen->clear();}
    context.cafudda(0.0);
  }
  require(live_stats(*b.screen).reason=="output-busy","CPU consumer starts from a genuinely skipped tick");
  freej_engine::FrameAccess::capture(*b.screen,true);auto observed=freej_engine::FrameAccess::viewport(*b.screen);
  require(observed&&observed->pixels==b.expected->pixels,"CPU consumer resolves current frozen skipped tick");
  require(live_stats(*b.screen).cpu_composites==1&&live_stats(*a.screen).cpu_composites==0&&context.show_frame==3,"CPU consumer stays local without a second show tick");
  hold_live_output_for_test(*b.screen,false);b.screen->show();
  std::ofstream out(dest/"consumer.json");out<<Json(Json::Object{{"showFrame",3},{"currentPixels",true},{"cpuComposites",1},{"siblingCPUComposites",0}}).dump()<<'\n';
}
}
int main(int argc,char **argv)try{
  require(argc==4,"driver destination font mode");std::filesystem::path dest=argv[1];std::filesystem::create_directories(dest);
  const bool bridge=std::string(argv[3])!="no-bridge";
  for(int scale:{100,150}){auto path=dest/std::to_string(scale);std::filesystem::create_directories(path);run(path,argv[2],scale,bridge);}
  consumer_pressure(dest);
  forced_pressure();
  std::cout<<"gpu-output-isolation: real two-output ticks, input/audio, held completions and window/device isolation passed\n";return 0;
}catch(const std::exception &error){std::cerr<<error.what()<<'\n';return 1;}
