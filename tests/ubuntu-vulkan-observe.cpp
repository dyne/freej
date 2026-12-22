// Test-only installed CLI observer. All rendering is forwarded to the package.
#include <layer.h>
#include <screen.h>
#include <sdl_screen.h>
#include "engine/live_viewport.h"
#include <SDL3/SDL.h>
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <dlfcn.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace {
void check(bool value,const char *why){if(!value)throw std::runtime_error(why);}
template<class T>T next(const char *name){
  auto value=reinterpret_cast<T>(dlsym(RTLD_NEXT,name));
  check(bool(value),name);return value;
}
bool enabled(){return std::getenv("FREEJ_INSTALLED_PROBE")!=nullptr;}
bool validation(){return std::getenv("FREEJ_INSTALLED_READBACK")!=nullptr;}
struct Raster:Layer {
  std::vector<std::uint32_t> pixels;
  Raster(unsigned w,unsigned h):pixels(w*h){
    geo.init(w,h,32);opened=true;type=Layer::VIDEOLAYER;
  }
  void *feed() override {throw std::runtime_error("held publication reevaluated");}
  void publish(){publish_frame(pixels.data());}
};
unsigned tick=0;
std::unique_ptr<Raster> background,video,logo;
bool collecting=false;
std::uint64_t uploads=0,logo_uploads=0,downloads=0,draws=0,presents=0,cpu_presents=0;
SDL_GPUDevice *device=nullptr;
std::set<SDL_GPUCommandBuffer*> swapchains;
const freej_engine::LiveViewportHooksV1 *backend=nullptr;
std::uint64_t hash(const std::vector<std::uint32_t>&pixels){
  std::uint64_t value=14695981039346656037ull;
  for(auto pixel:pixels)for(unsigned shift:{0u,8u,16u,24u}){value^=(pixel>>shift)&255;value*=1099511628211ull;}
  return value;
}
void prepare(ViewPort &screen){
  if(!enabled())return;
  check(screen.geo.w==400&&screen.geo.h==300,"installed probe viewport");
  check(tick<120,"duplicate composition");
  if(!background){
    background=std::make_unique<Raster>(400,300);video=std::make_unique<Raster>(64,48);logo=std::make_unique<Raster>(17,9);
    for(unsigned y=0;y<300;++y)for(unsigned x=0;x<400;++x)
      background->pixels[y*400+x]=0xff000000|(((x/20+y/20)%2)?0x234567:0x9abcde);
    for(unsigned y=0;y<9;++y)for(unsigned x=0;x<17;++x){
      unsigned a=(x+y)%3==0?0:((x+y)%3==1?127:255);
      logo->pixels[y*17+x]=(a<<24)|((x*13+17)<<16)|((y*23+19)<<8)|(x*7+y*11+3);
    }
    logo->pixels[0]=0xffff0000;logo->pixels[16]=0xff00ff00;
    logo->pixels[8*17]=0xff0000ff;logo->pixels.back()=0xffffff00;
    check(screen.add_layer(background.get())&&screen.add_layer(video.get())&&screen.add_layer(logo.get()),"installed sources attach");
    check(background->set_blit("SDL")&&video->set_blit("SDL")&&logo->set_blit("SRCALPHA"),"installed blit modes");
    background->publish();logo->publish();collecting=true;
  }
  if(tick==60){logo->pixels[4*17+8]=0xffed31a7;logo->publish();}
  video->geo.x=40+int(tick%31);video->geo.y=30+int(tick%23);video->need_crop=true;
  logo->geo.x=45+int(tick%73);logo->geo.y=35+int(tick%41);logo->need_crop=true;
  for(unsigned y=0;y<48;++y)for(unsigned x=0;x<64;++x)
    video->pixels[y*64+x]=0xff000000|(((tick*17+x*7)&255)<<16)|(((tick*3+y*29)&255)<<8)|((tick*11+x*13+y*3)&255);
  video->publish();
}
std::vector<std::uint32_t> expected(){
  auto pixels=background->pixels;
  for(unsigned y=0;y<48;++y)for(unsigned x=0;x<64;++x)
    pixels[(y+video->geo.y)*400+x+video->geo.x]=video->pixels[y*64+x];
  for(unsigned y=0;y<9;++y)for(unsigned x=0;x<17;++x){
    auto &before=pixels[(y+logo->geo.y)*400+x+logo->geo.x];auto source=logo->pixels[y*17+x];
    unsigned alpha=source>>24;std::uint32_t after=0xff000000;
    for(unsigned shift:{0u,8u,16u})
      after|=((((source>>shift)&255)*alpha+((before>>shift)&255)*(255-alpha))/255)<<shift;
    before=after;
  }
  return pixels;
}
void capture(SdlScreen &screen){
  auto reference=expected();std::vector<std::uint32_t> actual;
  if(backend){
    freej_engine::LiveSnapshotV1 snapshot;
    check(backend->call(screen,freej_engine::LiveViewportOp::snapshot,&snapshot)&&bool(snapshot.frame),"installed logical snapshot");
    actual=snapshot.frame->pixels;
  }else{
    auto *surface=screen.sdl_screen;
    for(unsigned y=0;y<300;++y){
      auto *row=reinterpret_cast<std::uint32_t*>(static_cast<unsigned char*>(surface->pixels)+y*surface->pitch);
      actual.insert(actual.end(),row,row+400);
    }
  }
  check(actual.size()==reference.size(),"installed readback extent");
  for(std::size_t n=0;n<actual.size();++n)if(actual[n]!=reference[n]){
    for(unsigned shift:{0u,8u,16u,24u})if(((actual[n]>>shift)&255)!=((reference[n]>>shift)&255)){
      std::fprintf(stderr,"INSTALLED_MISMATCH tick=%u x=%zu y=%zu channel=%u actual=%u expected=%u\n",
                   tick,n%400,n/400,shift/8,(actual[n]>>shift)&255,(reference[n]>>shift)&255);break;
    }
    throw std::runtime_error("installed independent scalar pixels");
  }
  if(tick==0||tick==59||tick==60||tick==119){
    std::ofstream out("frame-"+std::to_string(tick)+".bgra",std::ios::binary);
    out.write(reinterpret_cast<const char*>(actual.data()),actual.size()*4);
    int count=0;auto **windows=SDL_GetWindows(&count);check(count==1,"installed one window");
    auto props=SDL_GetWindowProperties(windows[0]);SDL_free(windows);
    auto *display=static_cast<Display*>(SDL_GetPointerProperty(props,SDL_PROP_WINDOW_X11_DISPLAY_POINTER,nullptr));
    auto window=SDL_GetNumberProperty(props,SDL_PROP_WINDOW_X11_WINDOW_NUMBER,0);
    check(display&&window,"installed native X11 identity");
    bool matches=false;const auto deadline=SDL_GetTicks()+5000;
    do{
      SDL_PumpEvents();XSync(display,False);
      auto *image=XGetImage(display,window,0,0,400,300,AllPlanes,ZPixmap);
      check(image,"installed actual presentation image");matches=true;
      for(unsigned y=0;y<300&&matches;++y)for(unsigned x=0;x<400;++x)
        if((XGetPixel(image,x,y)&0xffffff)!=(actual[y*400+x]&0xffffff)){matches=false;break;}
      XDestroyImage(image);
    }while(!matches&&SDL_GetTicks()<deadline);
    check(matches,"installed visible/logical pixels");
  }
  std::ofstream trace("pixels.ndjson",std::ios::app);
  trace<<"{\"tick\":"<<tick<<",\"fnv64\":\""<<hash(actual)<<"\"}\n";
}
}

namespace freej_engine {
void register_live_viewport_v1(const LiveViewportHooksV1 *hooks){
  backend=hooks;
  next<void(*)(const LiveViewportHooksV1*)>("_ZN12freej_engine25register_live_viewport_v1EPKNS_19LiveViewportHooksV1E")(hooks);
}
}
void ViewPort::blit_layers(bool picture){
  prepare(*this);
  ::next<void(*)(ViewPort*,bool)>("_ZN8ViewPort11blit_layersEb")(this,picture);
}
void SdlScreen::show(){
  const auto before=presents;
  auto real=::next<void(*)(SdlScreen*)>("_ZN9SdlScreen4showEv");
  real(this);
  if(!enabled())return;
  if(backend){
    // Test synchronization only; retries present the same committed frame.
    const auto deadline=SDL_GetTicks()+5000;
    while(presents==before&&SDL_GetTicks()<deadline){
      check(device,"installed live device for deferred present");
      check(SDL_WaitForGPUIdle(device),"installed wait");real(this);
    }
    check(presents==before+1,"installed actual GPU present");
  }
  if(validation())capture(*this);
  std::ofstream trace("trace.ndjson",std::ios::app);
  trace<<"{\"tick\":"<<tick<<",\"uploads\":"<<uploads<<",\"logoUploads\":"<<logo_uploads
       <<",\"downloads\":"<<downloads<<",\"draws\":"<<draws<<",\"presents\":"<<presents
       <<",\"cpuPresents\":"<<cpu_presents<<"}\n";
  ++tick;
}
extern "C" SDL_GPUDevice *SDL_CreateGPUDevice(SDL_GPUShaderFormat formats,bool debug,const char *name){
  device=next<decltype(&SDL_CreateGPUDevice)>("SDL_CreateGPUDevice")(formats,debug,name);return device;
}
extern "C" SDL_GPUDevice *SDL_CreateGPUDeviceWithProperties(SDL_PropertiesID props){
  device=next<decltype(&SDL_CreateGPUDeviceWithProperties)>("SDL_CreateGPUDeviceWithProperties")(props);
  return device;
}
extern "C" void SDL_DestroyGPUDevice(SDL_GPUDevice *value){
  next<decltype(&SDL_DestroyGPUDevice)>("SDL_DestroyGPUDevice")(value);if(value==device)device=nullptr;
}
extern "C" void SDL_UploadToGPUTexture(SDL_GPUCopyPass *pass,const SDL_GPUTextureTransferInfo *source,const SDL_GPUTextureRegion *dest,bool cycle){
  if(collecting){uploads+=std::uint64_t(dest->w)*dest->h*4;if(dest->w==17&&dest->h==9)++logo_uploads;}
  next<decltype(&SDL_UploadToGPUTexture)>("SDL_UploadToGPUTexture")(pass,source,dest,cycle);
}
extern "C" void SDL_DownloadFromGPUTexture(SDL_GPUCopyPass *pass,const SDL_GPUTextureRegion *source,const SDL_GPUTextureTransferInfo *dest){
  if(collecting)downloads+=std::uint64_t(source->w)*source->h*4;
  next<decltype(&SDL_DownloadFromGPUTexture)>("SDL_DownloadFromGPUTexture")(pass,source,dest);
}
extern "C" void SDL_DrawGPUPrimitives(SDL_GPURenderPass *pass,Uint32 vertices,Uint32 instances,Uint32 first,Uint32 base){
  if(collecting)++draws;
  next<decltype(&SDL_DrawGPUPrimitives)>("SDL_DrawGPUPrimitives")(pass,vertices,instances,first,base);
}
extern "C" bool SDL_AcquireGPUSwapchainTexture(SDL_GPUCommandBuffer *command,SDL_Window *window,SDL_GPUTexture **texture,Uint32 *width,Uint32 *height){
  bool ok=next<decltype(&SDL_AcquireGPUSwapchainTexture)>("SDL_AcquireGPUSwapchainTexture")(command,window,texture,width,height);
  if(collecting&&ok&&*texture)swapchains.insert(command);return ok;
}
extern "C" SDL_GPUFence *SDL_SubmitGPUCommandBufferAndAcquireFence(SDL_GPUCommandBuffer *command){
  auto *fence=next<decltype(&SDL_SubmitGPUCommandBufferAndAcquireFence)>("SDL_SubmitGPUCommandBufferAndAcquireFence")(command);
  if(swapchains.erase(command)&&fence)++presents;return fence;
}
extern "C" bool SDL_UpdateWindowSurface(SDL_Window *window){
  bool ok=next<decltype(&SDL_UpdateWindowSurface)>("SDL_UpdateWindowSurface")(window);
  if(collecting&&ok)++cpu_presents;return ok;
}
