// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/show_live.h"
#include <X11/Xlib.h>
#include <X11/Xutil.h>
#include <array>
#include <iostream>
#include <stdexcept>
#include <string_view>

namespace {
void require(bool ok,const char *what) {
  if(!ok)throw std::runtime_error(std::string(what)+": "+SDL_GetError());
}

std::vector<unsigned char> rgba(const SDL_Surface &surface) {
  std::vector<unsigned char> pixels(std::size_t(surface.w)*surface.h*4);
  require(SDL_ConvertPixels(surface.w,surface.h,surface.format,surface.pixels,surface.pitch,
      SDL_PIXELFORMAT_RGBA32,pixels.data(),surface.w*4),"convert oracle pixels");
  return pixels;
}

void check_gpu(freej_gpu::LiveShow &show,const SDL_Surface &reference) {
  show.test_pool([&](auto &pool,auto token) {
    require(token && pool.stats().downloads==0,"actual GPU presentation required with no display downloads");
    std::vector<unsigned char> pixels;
    require(pool.materialize(token,pixels) && pixels==rgba(reference),"GPU output differs from CPU mixer");
  });
}

void check_window(SDL_Window &window,const SDL_Surface &reference) {
  const auto properties=SDL_GetWindowProperties(&window);
  auto *display=static_cast<Display*>(SDL_GetPointerProperty(properties,SDL_PROP_WINDOW_X11_DISPLAY_POINTER,nullptr));
  const auto id=SDL_GetNumberProperty(properties,SDL_PROP_WINDOW_X11_WINDOW_NUMBER,0);
  require(display && id,"X11 show window");
  const auto bytes=rgba(reference);
  const auto expected=[&](int x,int y) {
    const auto offset=std::size_t(y*reference.w+x)*4;
    return (unsigned(bytes[offset])<<16)|(unsigned(bytes[offset+1])<<8)|bytes[offset+2];
  };
  const auto start=SDL_GetTicks();
  while(SDL_GetTicks()-start<2000) {
    SDL_PumpEvents();
    auto *image=XGetImage(display,id,0,0,128,96,AllPlanes,ZPixmap);
    if(image) {
      const auto rgb=[&](int x,int y){return XGetPixel(image,x,y)&0xffffff;};
      const bool match=rgb(64,8)==0 && rgb(64,88)==0 && rgb(4,20)==expected(0,0) &&
          rgb(4,44)==expected(0,3) && rgb(76,60)==expected(9,5);
      XDestroyImage(image);
      if(match)return;
    }
    SDL_Delay(10);
  }
  require(false,"window did not contain the ordered frame with black bars");
}
}

int main(int argc,char **argv) {
  try {
    require(argc==4,"present harness arguments");
    require(SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION,"0"),"select CPU fallback framebuffer");
    require(SDL_Init(SDL_INIT_VIDEO),"initialize video");
    struct Quit { ~Quit(){SDL_Quit();} } quit;
    std::unique_ptr<SDL_Window,decltype(&SDL_DestroyWindow)> window{
      SDL_CreateWindow("Standalone draw test",128,96,0),SDL_DestroyWindow};
    require(bool(window),"create show window");
    const auto format=freej_mixer::pixel_format();
    freej_mixer::Surface target(SDL_CreateSurface(16,8,format),SDL_DestroySurface);
    freej_mixer::Surface oracle(SDL_CreateSurface(16,8,format),SDL_DestroySurface);
    require(target && oracle,"create canvases");
    std::array<std::uint32_t,16*8> movie{};
    std::array<std::uint32_t,8*5> drawing{};
    movie.fill(0xff174b95);
    for(unsigned i=0;i<drawing.size();++i)drawing[i]=((i*41)%256<<24)|0x00b81249;
    using freej_mixer::Operation;
    const auto make_draws=[](auto &base,auto &art) {
      return std::vector<freej_mixer::Draw>{
        {{base.data(),16,8,64},{0,0,16,8},LayoutFit::stretch,255,Operation::sdl},
        {{art.data(),8,5,32},{-2,2,8,5},LayoutFit::stretch,193,Operation::source_alpha}
      };
    };
    // Controlled post-filter storage serves the same sampling callback used
    // by the Windows show host. It is overwritten for every sampled tick.
    auto filtered_movie=movie;
    auto filtered_drawing=drawing;
    unsigned movie_samples=0,js_samples=0,movie_filters=0,js_filters=0;
    const auto sample=[&] {
      ++movie_samples;
      filtered_movie=movie;
      ++movie_filters;
      for(auto &pixel:filtered_movie)pixel^=0x00001000;
      ++js_samples;
      filtered_drawing=drawing;
      ++js_filters;
      for(auto &pixel:filtered_drawing)pixel^=0x00000010;
      return make_draws(filtered_movie,filtered_drawing);
    };
    const auto clear_reference=[&] {
      auto source=movie;
      auto art=drawing;
      for(auto &pixel:source)pixel^=0x1000;
      for(auto &pixel:art)pixel^=0x10;
      freej_mixer::Renderer mixer;
      require(SDL_ClearSurface(oracle.get(),0,0,0,1) && !mixer.render(oracle.get(),make_draws(source,art)),
              "CPU oracle");
    };
    const auto once=[&](unsigned before) {
      require(movie_samples==before+1 && js_samples==before+1 &&
              movie_filters==before+1 && js_filters==before+1,"sample and filter exactly once per producer");
    };
    freej_mixer::Renderer mixer;
    if(std::string_view(argv[3])=="no-bridge") {
      require(!mixer.render(target.get(),sample()),"CPU-only control");
      throw std::runtime_error("actual GPU presentation required");
    }
    using freej_gpu::LiveShow;
    using Display=LiveShow::Display;
    using namespace std::chrono_literals;
    for(int mode:{1,2}) {
      LiveShow show(*window);
      movie.fill(0xff174b95+unsigned(mode)*0x100000);
      clear_reference();
      const auto count=movie_samples;
      show.test_pool([&](auto &pool,auto){pool.defer_present_for_test(mode);});
      require(show.render(*target,sample,true,false,12ms)==Display::deferred,"drawable defers composed tick");
      once(count);
      freej_gpu::FrameToken pending;
      std::uint64_t fences=0,uploads=0;
      const auto costs=show.test_costs();
      show.test_pool([&](auto &pool,auto token) {
        pending=token;
        require(token && pool.stats().inflight==1 && pool.stats().downloads==0,"one deferred submission");
        fences=pool.stats().fences;
        uploads=pool.uploads().upload_bytes;
        pool.defer_present_for_test(mode);
      });
      auto retry_time=LiveShow::Clock::now()+1s;
      require(!show.retry(LiveShow::Clock::time_point{}),"retry has a minimum interval");
      require(show.retry(retry_time)==Display::deferred && !show.retry(retry_time),"repeated deferral is paced");
      filtered_movie.fill(0xffffffff);
      filtered_drawing.fill(0);
      require(show.retry(retry_time+1s)==Display::presented,"retry presents same committed tick");
      require(!show.retry(retry_time+2s),"successful retry clears deferred state");
      once(count);
      show.test_pool([&](auto &pool,auto token) {
        require(token.serial==pending.serial && token.epoch==pending.epoch && pool.stats().inflight==1 &&
                pool.stats().fences==fences+1 && pool.uploads().upload_bytes==uploads && pool.stats().downloads==0,
                "retry only adds a presentation fence");
      });
      require(show.test_costs().gpu_draws==costs.gpu_draws && show.test_costs().gpu_commits==costs.gpu_commits,
              "retry preserves draw and generation counts");
      check_window(*window,*oracle);
      check_gpu(show,*oracle);

      show.test_pool([&](auto &pool,auto){pool.defer_present_for_test(mode);});
      require(show.render(*target,sample,true,false,24ms)==Display::deferred,"defer before logical resize");
      show.resize();
      require(!show.retry(retry_time+3s),"resize drops old pending presentation");
      show.test_pool([&](auto &pool,auto){
        require(pool.drain(),"settle first resized generation");
        pool.defer_present_for_test(mode);
      });
      require(show.render(*target,sample,true,false,36ms)==Display::deferred,"defer before next tick");
      show.test_pool([](auto &pool,auto){require(pool.drain(),"settle superseded generation");});
      require(show.render(*target,sample,true,false,48ms)==Display::presented && !show.retry(retry_time+4s),
              "new tick supersedes pending presentation");
      show.test_pool([&](auto &pool,auto){
        require(pool.drain(),"settle latest presentation");
        pool.defer_present_for_test(mode);
      });
      require(show.render(*target,sample,true,false,60ms)==Display::deferred,"defer before owner stops");
    } // The next owner can claim the window after deferred teardown.
    {
      LiveShow show(*window);
      clear_reference();
      const auto count=movie_samples;
      require(show.render(*target,sample,true,false,42ms)==Display::presented &&
              show.test_costs().gpu_draws==2,"ordered mixed draws");
      once(count);
      require(!SDL_WindowHasSurface(window.get()),"GPU frames never claim a CPU surface");
      check_window(*window,*oracle);
      check_gpu(show,*oracle);
      // Reusing the producer buffers must leave the previous clear tick
      // available for the first accumulating tick, even under pressure.
      movie.fill(0xfff0a000);
      drawing.fill(0x608120f0);
      auto top=make_draws(movie,drawing).back();
      std::array<std::uint32_t,8*5> expected_art;
      expected_art.fill(0x608120e0);
      top.frame.pixels=expected_art.data();
      require(!mixer.render(oracle.get(),std::span(&top,1)),"CPU accumulated oracle");
      show.test_pool([](auto &pool,auto){pool.admission_pressure_for_test(1,false);});
      const auto sample_top=[&] { return std::vector{sample().back()}; };
      require(show.render(*target,sample_top,false,false,77ms)==Display::cpu && rgba(*target)==rgba(*oracle),
              "queue pressure restores prior immutable tick and releases claim");
      once(count+1);
    }
    {
      LiveShow show(*window);
      clear_reference();
      const auto count=movie_samples;
      show.test_pool([](auto &pool,auto){pool.abort_submissions_for_test(1);});
      require(show.render(*target,sample,true,false,100ms)==Display::presented && rgba(*target)==rgba(*oracle),
              "cancelled GPU frame reuses prepared inputs");
      once(count);
      show.test_pool([&](auto &pool,auto token){
        require(token && pool.stats().cancelled>0 && pool.stats().downloads==0,"cancel and upload coverage");
        require(pool.drain(),"settle submit before injecting device loss");
        pool.fail_submit_for_test();
      });
      bool failed=false;
      try { show.render(*target,sample,true,false,141ms); }
      catch(const std::runtime_error &error) { failed=std::string_view(error.what())=="vulkan display failed"; }
      require(failed && rgba(*target)==rgba(*oracle),"device loss resolves frozen tick and reports Vulkan error");
      once(count+1);
    }
    {
      LiveShow show(*window);
      const auto count=movie_samples;
      show.test_pool([](auto &pool,auto){pool.admission_pressure_for_test(2,true);});
      require(show.render(*target,sample,true,false,182ms)==Display::cpu && rgba(*target)==rgba(*oracle),
              "byte budget keeps exact CPU result");
      once(count);
    }
    {
      namespace observing=freej_engine::observation;
      using freej_show::PixelObserver;
      LiveShow show(*window);
      freej_show::ShowObservation observations;
      observing::Ledger ledger(64,8);
      observing::active.store(&ledger);
      struct ResetLedger { ~ResetLedger(){observing::active.store(nullptr);} } reset;
      const auto count=movie_samples;
      unsigned acquired=0;
      const auto read=[&](PixelObserver consumer,auto time) {
        return observations.read(consumer,[&] {
          ++acquired;
          return show.observe(*target,observations.index(),time,consumer);
        });
      };
      require(show.render(*target,sample,true,false,200ms)==Display::presented,"display-only first tick");
      once(count);
      show.test_pool([](auto &pool,auto){require(pool.stats().downloads==0,"display-only does not download");});
      observations.publish(0);
      auto capture=read(PixelObserver::capture,200ms);
      auto client=read(PixelObserver::frames,200ms);
      std::vector<std::uint8_t> captured;
      freej_show::show_rgba(*capture,captured,0,PixelObserver::capture);
      require(capture==client && acquired==1 && capture->timestamp==200ms && captured==rgba(*oracle),
              "two readers share the exact first GPU generation");
      show.test_pool([](auto &pool,auto){
        require(pool.stats().downloads==1 && pool.stats().download_bytes==16*8*4,"one charged GPU readback");
        require(pool.drain(),"settle first observed generation");
      });

      show.resize();
      observations.reset();
      target.reset(SDL_CreateSurface(16,10,format));
      oracle.reset(SDL_CreateSurface(16,10,format));
      require(target && oracle,"resize observed canvas");
      movie.fill(0xff913c49);
      clear_reference();
      require(show.render(*target,sample,true,true,250ms)==Display::presented,"known CPU observer uses CPU composition");
      observations.publish(1);
      auto resized=read(PixelObserver::export_file,250ms);
      const auto view=freej_show::show_pixel_surface(*resized);
      require(resized->layout.height==10 && capture->layout.height==8 && resized->timestamp==250ms &&
              rgba(*view)==rgba(*oracle),"export and delayed reader keep their own extents and pixels");
      show.test_pool([](auto &pool,auto){
        require(pool.stats().downloads==1 && pool.drain(),"CPU observer adds no download");
      });

      movie.fill(0xff635439);
      clear_reference();
      require(show.render(*target,sample,true,false,300ms)==Display::presented,"old CPU leases allow display");
      observations.publish(2);
      bool bounded=false;
      try { (void)read(PixelObserver::capture,300ms); }
      catch(const std::runtime_error &error) {
        bounded=std::string_view(error.what())=="show pixel observers still hold two generations";
      }
      require(bounded && acquired==2,"delayed readers cannot start a third observation");
      std::vector<std::uint8_t> delayed;
      freej_show::show_rgba(*client,delayed,0,PixelObserver::frames);
      require(delayed==captured && capture==client,"later drawing cannot mutate held pixels");
      capture.reset();
      client.reset();
      const auto reloaded=read(PixelObserver::capture,300ms);
      const auto newest=freej_show::show_pixel_surface(*reloaded);
      require(rgba(*newest)==rgba(*oracle) && acquired==3,"release permits observation of the newest tick");
      observations.reset();
      bool cancelled=false;
      try { (void)read(PixelObserver::capture,300ms); }
      catch(const std::logic_error&) { cancelled=true; }
      require(cancelled && acquired==3 && rgba(*view)!=rgba(*newest),"cancel clears publication and retains old readers");

      const auto spans=ledger.spans();
      auto charged=[&](PixelObserver consumer,std::uint64_t index,std::uint64_t bytes) {
        const auto count=std::count_if(spans.begin(),spans.end(),[&](const auto &span) {
          const auto &amount=span.counts[unsigned(observing::Counter::bytes)];
          return span.stage==observing::Stage::transfer && span.pixel_observer==consumer && span.source_frame==index &&
              amount.observed && amount.value==bytes;
        });
        require(count==1,"transfer charged once to the requesting observer");
      };
      charged(PixelObserver::capture,0,16*8*4);
      charged(PixelObserver::frames,0,0);
      charged(PixelObserver::export_file,1,0);
      charged(PixelObserver::capture,2,16*10*4);
    }
    require(SDL_GetWindowSurface(window.get())!=nullptr,"CPU surface after release");
    require(SDL_DestroyWindowSurface(window.get()),"destroy CPU surface");
    std::cout << "ordered mixed draws, once-only sampling and filtering, drawable retries, resize, supersession, "
                 "deferred teardown, queue and budget pressure, cancellation, device loss, shared observation, "
                 "delayed reader bound, per-observer transfer counts\n";
    return 0;
  } catch(const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
  }
}
