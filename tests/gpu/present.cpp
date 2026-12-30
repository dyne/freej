#include "gpu/live.h"
#include "replay_fixture.h"
#include <sdl_screen.h>
#include <blitter.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cstring>
using namespace freej_gpu;
using freej_gpu_test::require;
#include "decode_worker.h"
namespace {
struct Raster:Layer {
  std::vector<std::uint32_t> pixels;
  Raster(unsigned w,unsigned h):pixels(w*h) {geo.init(w,h,32);opened=true;}
  void *feed() override {return pixels.data();}
  void publish(){publish_frame(pixels.data());}
};
void ppm(const std::filesystem::path &path,unsigned w,unsigned h,const std::vector<std::uint32_t>&pixels) {
  std::ofstream out(path,std::ios::binary);out<<"P6\n"<<w<<" "<<h<<"\n255\n";
  for(auto p:pixels){const char rgb[]={char(p>>16),char(p>>8),char(p)};out.write(rgb,3);}
}
SDL_Window *window() {
  int count=0;auto **all=SDL_GetWindows(&count);require(count==1,"one live SDL window");
  auto *result=all[0];SDL_free(all);return result;
}
std::vector<std::uint32_t> window_pixels(SDL_Window *w,int width,int height) {
  auto props=SDL_GetWindowProperties(w);
  auto *display=static_cast<Display*>(SDL_GetPointerProperty(props,SDL_PROP_WINDOW_X11_DISPLAY_POINTER,nullptr));
  auto id=SDL_GetNumberProperty(props,SDL_PROP_WINDOW_X11_WINDOW_NUMBER,0);
  require(display && id,"X11 window identity");
  XSync(display,False);
  auto *image=XGetImage(display,id,0,0,width,height,AllPlanes,ZPixmap);
  require(image,"actual window image");
  std::vector<std::uint32_t> pixels(width*height);
  for(int y=0;y<height;++y)for(int x=0;x<width;++x)pixels[y*width+x]=XGetPixel(image,x,y)&0xffffff;
  XDestroyImage(image);return pixels;
}
}
int main(int argc,char **argv)try {
  if(argc==4 && std::string(argv[3]).rfind("decode-",0)==0)return decode_worker(argv[1],argv[2],argv[3]);
  require(argc==4,"usage: gpu-present-driver destination font normal|no-bridge");
  const std::filesystem::path dest=argv[1];std::filesystem::create_directories(dest);
  const std::string mode=argv[3];
  const bool delayed=mode=="stale-restore" || mode=="no-restore-observation";
  if(std::string(argv[3])!="no-bridge")enable_live();
  require(TTF_Init(),"TTF init");
  const auto dimensions=delayed?std::vector{std::pair{400,300}}:std::vector{std::pair{400,300},std::pair{1280,720}};
  const auto scales=delayed?std::vector{100}:std::vector{100,150};
  for(auto [width,height]:dimensions)for(int scale:scales) {
    SdlScreen screen;require(screen.init(width,height,32),"live viewport init");
    auto *w=window();const auto id=SDL_GetWindowID(w);
    Raster background(width,height);
    for(int y=0;y<height;++y)for(int x=0;x<width;++x)
      background.pixels[y*width+x]=0xff000000|(((x/20+y/20)%2)?0x234567:0x9abcde);
    background.pixels[0]=0xffff0000;background.pixels[width-1]=0xff00ff00;
    background.pixels[(height-1)*width]=0xff0000ff;background.pixels.back()=0xffffff00;
    auto *font=TTF_OpenFont(argv[2],24.f*scale/100);require(font,"font open");
    auto *text=TTF_RenderText_Blended(font,"FreeJ GPU  Aa 0123",0,SDL_Color{255,240,170,255});
    require(text,"text raster");
    auto *native=SDL_ConvertSurface(text,SDL_PIXELFORMAT_ARGB8888);require(native,"text native format");
    Raster caption(native->w,native->h);
    for(int y=0;y<native->h;++y)std::memcpy(caption.pixels.data()+y*native->w,static_cast<char*>(native->pixels)+y*native->pitch,native->w*4);
    caption.geo.x=17;caption.geo.y=39;
    require(screen.add_layer(&background)&&screen.add_layer(&caption),"attach rasters");
    // The full-size opaque source still uses the destination-reading
    // SRCALPHA path. A partial caption follows on the opposite attachment.
    require(background.set_blit(delayed?"SDL":"SRCALPHA")&&caption.set_blit("SRCALPHA"),"blit modes");
    background.publish();caption.publish();screen.clear();screen.blit_layers();screen.show();
    const auto stats=live_stats(screen);require(stats.presents==1,"actual GPU presentation required");
    require(stats.costs.download_bytes==0,"display-only zero downloads");
    std::cout<<"composition "<<width<<"x"<<height<<" font="<<scale<<" draws="<<stats.costs.gpu_draws
      <<" copy_bytes="<<stats.costs.canvas_copy_bytes
      <<" copy_commands="<<stats.costs.canvas_copy_bytes/(std::uint64_t(width)*height*4)<<"\n";
    auto logical=capture_live(screen);require(bool(logical),"logical target capture");
    {
      SdlScreen cpu(true);require(cpu.init(width,height,32),"CPU oracle init");
      Raster bg(width,height),fg(caption.geo.w,caption.geo.h);
      bg.pixels=background.pixels;fg.pixels=caption.pixels;fg.geo.x=17;fg.geo.y=39;
      require(cpu.add_layer(&bg)&&cpu.add_layer(&fg),"CPU oracle attach");
      require(bg.set_blit("SDL")&&fg.set_blit("SRCALPHA"),"CPU oracle modes");
      bg.publish();fg.publish();cpu.clear();cpu.blit_layers();
      auto *expected=static_cast<std::uint32_t*>(cpu.get_surface());
      require(logical->pixels.size()==std::size_t(width)*height,"logical extent");
      require(std::equal(logical->pixels.begin(),logical->pixels.end(),expected),"independent CPU oracle");
      unsigned text_pixels=0;
      for(std::size_t n=0;n<logical->pixels.size();++n)if(logical->pixels[n]!=background.pixels[n])++text_pixels;
      require(text_pixels>100,"visible text coverage");
      ppm(dest/(std::to_string(width)+"x"+std::to_string(height)+"-"+std::to_string(scale)+"-cpu.ppm"),width,height,
          std::vector<std::uint32_t>(expected,expected+std::size_t(width)*height));
      cpu.rem_layer(&fg);cpu.rem_layer(&bg);
    }
    // Validation waits only; the display path does not wait for GPU idle.
    std::vector<std::uint32_t> visible;
    const auto deadline=SDL_GetTicks()+5000;
    do {SDL_PumpEvents();visible=window_pixels(w,width,height);}
    while(visible[0]!=0xff0000 && SDL_GetTicks()<deadline);
    for(std::size_t n=0;n<visible.size();++n)require(visible[n]==(logical->pixels[n]&0xffffff),"window/logical RGB mismatch");
    const auto stem=std::to_string(width)+"x"+std::to_string(height)+"-"+std::to_string(scale);
    ppm(dest/(stem+"-window.ppm"),width,height,visible);
    ppm(dest/(stem+"-logical.ppm"),width,height,logical->pixels);
    // SDL window-surface acquisition must be impossible after a GPU claim.
    require(!SDL_WindowHasSurface(w),"GPU route never acquires a software window surface");
    const auto before=live_stats(screen);
    defer_live_for_test(screen,1);screen.show();
    defer_live_for_test(screen,2);screen.show();
    require(live_stats(screen).deferred==before.deferred+2,"null acquisition and zero extent defer");
    screen.show();require(live_stats(screen).presents==before.presents+1,"restore presents same logical canvas");
    DeviceOwner::cancel_dispatch_for_test(true);screen.show();
    DeviceOwner::cancel_dispatch_for_test(false);
    require(!SDL_WindowHasSurface(w),"cancelled native dispatch must not acquire a window surface");
    require(live_stats(screen).presents==before.presents+1,"cancelled dispatch submits nothing");
    for(auto [scaled_w,scaled_h]:{std::pair{width+64,height+48},
                                 std::pair{width+37,height+19},std::pair{width-73,height-41}}) {
    require(SDL_SetWindowSize(w,scaled_w,scaled_h),"drawable resize");
    SDL_SyncWindow(w);SDL_PumpEvents();
    int actual_w=0,actual_h=0;
    require(SDL_GetWindowSizeInPixels(w,&actual_w,&actual_h)&&actual_w==scaled_w&&actual_h==scaled_h,
            "actual drawable dimensions");
    require(screen.geo.w==unsigned(width)&&screen.geo.h==unsigned(height),"logical extent stays fixed");
    std::vector<std::uint32_t> scaled_expected(scaled_w*scaled_h);
    auto *scale_source=SDL_CreateSurfaceFrom(width,height,SDL_PIXELFORMAT_ARGB8888,
                                             const_cast<std::uint32_t*>(logical->pixels.data()),width*4);
    auto *scale_target=SDL_CreateSurface(scaled_w,scaled_h,SDL_PIXELFORMAT_ARGB8888);
    require(scale_source && scale_target,"CPU scaling surfaces");
    require(SDL_SetSurfaceBlendMode(scale_source,SDL_BLENDMODE_NONE) &&
            SDL_BlitSurfaceScaled(scale_source,nullptr,scale_target,nullptr,SDL_SCALEMODE_NEAREST),"CPU nearest scale");
    for(int y=0;y<scaled_h;++y)for(int x=0;x<scaled_w;++x)
      scaled_expected[y*scaled_w+x]=*(reinterpret_cast<std::uint32_t*>(
        static_cast<unsigned char*>(scale_target->pixels)+y*scale_target->pitch)+x)&0xffffff;
    SDL_DestroySurface(scale_target);SDL_DestroySurface(scale_source);
    const auto scale_deadline=SDL_GetTicks()+5000;
    do {screen.show();SDL_PumpEvents();visible=window_pixels(w,scaled_w,scaled_h);}
    while(visible!=scaled_expected && SDL_GetTicks()<scale_deadline);
    const auto scaled_stem=stem+"-scaled-"+std::to_string(scaled_w)+"x"+std::to_string(scaled_h);
    ppm(dest/(scaled_stem+"-window.ppm"),scaled_w,scaled_h,visible);
    ppm(dest/(scaled_stem+"-expected.ppm"),scaled_w,scaled_h,scaled_expected);
    require(visible==scaled_expected,"final nearest scale to drawable");
    }
    require(SDL_SetWindowSize(w,width,height),"restore drawable size");SDL_SyncWindow(w);SDL_PumpEvents();
    std::vector<std::uint32_t> expected_rgb(logical->pixels.size());
    std::transform(logical->pixels.begin(),logical->pixels.end(),expected_rgb.begin(),[](auto p){return p&0xffffff;});
    // Controlled late observation uses a genuine prior X11 image at the same
    // dimensions, before the restored present; no GPU output is changed.
    std::vector<std::uint32_t> stale;
    if(delayed) {
      stale=window_pixels(w,width,height);
      require(stale.size()==expected_rgb.size() && stale!=expected_rgb,"discriminating stale restored observation");
    }
    require(SDL_MinimizeWindow(w),"minimize request");SDL_SyncWindow(w);SDL_PumpEvents();
    require(SDL_GetWindowFlags(w)&SDL_WINDOW_MINIMIZED,"actual minimized state");
    const auto minimized=live_stats(screen);screen.show();
    require(live_stats(screen).deferred==minimized.deferred+1,"minimized presentation defers");
    require(SDL_GetWindowID(w)==id,"minimize identity");
    const auto restore_before=live_stats(screen).presents;
    require(SDL_RestoreWindow(w),"restore request");SDL_SyncWindow(w);SDL_PumpEvents();
    require(!(SDL_GetWindowFlags(w)&SDL_WINDOW_MINIMIZED),"actual restored state");
    const auto restore_deadline=SDL_GetTicks()+5000;
    do {screen.show();SDL_PumpEvents();}
    while(live_stats(screen).presents==restore_before && SDL_GetTicks()<restore_deadline);
    require(live_stats(screen).presents==restore_before+1,"one restored presentation submitted");
    auto restored=capture_live(screen);
    require(bool(restored) && restored->pixels==logical->pixels,"restored logical canvas exactly preserved");
    visible=window_pixels(w,width,height);
    if(delayed)visible=stale;
    unsigned first_mismatches=0;
    for(std::size_t n=0;n<visible.size();++n)first_mismatches+=visible[n]!=expected_rgb[n];
    if(first_mismatches)ppm(dest/(stem+"-restore-first.ppm"),width,height,visible);
    unsigned observations=1;
    // Submission and logical readback do not order X11's visible image. Observe
    // the same submitted operation; do not redraw or relax any pixel equality.
    const auto visible_deadline=SDL_GetTicks()+5000;
    while(mode!="no-restore-observation" && visible!=expected_rgb && SDL_GetTicks()<visible_deadline) {
      SDL_PumpEvents();visible=window_pixels(w,width,height);++observations;
    }
    if(first_mismatches || visible!=expected_rgb) {
      ppm(dest/(stem+"-restore-final.ppm"),width,height,visible);
      ppm(dest/(stem+"-restore-expected.ppm"),width,height,expected_rgb);
    }
    std::ofstream receipt(dest/(stem+"-restore.json"));
    receipt<<"{\"width\":"<<width<<",\"height\":"<<height<<",\"first_mismatches\":"<<first_mismatches
      <<",\"observations\":"<<observations<<",\"injected_prior_observation\":"<<(delayed?"true":"false")
      <<",\"present_delta\":"<<live_stats(screen).presents-restore_before
      <<",\"matched\":"<<(visible==expected_rgb?"true":"false")<<"}\n";
    require(visible==expected_rgb,"restored content");
    require(live_stats(screen).presents==restore_before+1,"observation never resubmits restored operation");
    screen.fullscreen();screen.show();SDL_SyncWindow(w);SDL_PumpEvents();
    require(SDL_GetWindowFlags(w)&SDL_WINDOW_FULLSCREEN,"fullscreen entered");
    screen.fullscreen();screen.show();SDL_SyncWindow(w);SDL_PumpEvents();
    require(!(SDL_GetWindowFlags(w)&SDL_WINDOW_FULLSCREEN),"fullscreen left");
    screen.resize(width+8,height+6);screen.clear();screen.blit_layers();screen.show();
    require(SDL_GetWindowID(w)==id,"resize keeps identity");
    SDL_Event event{};event.type=SDL_EVENT_WINDOW_CLOSE_REQUESTED;event.window.windowID=id;
    require(SDL_PushEvent(&event),"close event");bool close=false;
    while(SDL_PollEvent(&event))if(event.type==SDL_EVENT_WINDOW_CLOSE_REQUESTED&&event.window.windowID==id)close=true;
    require(close,"close routing");
    screen.rem_layer(&caption);screen.rem_layer(&background);
    SDL_DestroySurface(native);SDL_DestroySurface(text);TTF_CloseFont(font);
    std::cout<<stem<<" captured; presents="<<live_stats(screen).presents<<"\n";
  }
  TTF_Quit();std::cout<<"gpu-present: "<<(delayed?1:4)<<" paired captures and lifecycle controls passed\n";return 0;
}catch(const std::exception&e){std::cerr<<e.what()<<": "<<SDL_GetError()<<"\n";return 1;}
