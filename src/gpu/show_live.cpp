// SPDX-License-Identifier: GPL-3.0-or-later
#include "show_live.h"
#include "../engine/frame_diagnostics.h"
#include <blitter.h>
#include <cstring>
#include <stdexcept>

namespace freej_gpu {
namespace {
namespace obs = freej_engine::observation;
constexpr std::uint64_t output=1; // One output per DeviceOwner.
using freej_mixer::Operation;

freej_engine::FrameLease freeze(freej_engine::FrameStore &frames, freej_mixer::Frame frame) {
  using namespace freej_engine;
  frames.publish(frames.prepare(frame.pixels,{unsigned(frame.width),unsigned(frame.height),
      std::size_t(frame.pitch),FrameFormat::rgba32}));
  return frames.acquire();
}

bool prepare(CanvasInput &input, std::span<const freej_mixer::Draw> draws, obs::LiveWork &work,
             const std::optional<CanvasInput> &previous) {
  work.fallback="draw-limit";
  if(draws.size()>256)return false;
  std::uint64_t recovery_bytes=0;
  freej_engine::FrameStore frames;
  for(const auto &draw:draws) {
    work.fallback="unsupported-operation";
    if(draw.operation!=Operation::sdl && draw.operation!=Operation::source_alpha)return false;
    const auto &f=draw.frame;
    work.fallback="invalid-source";
    if(!f.pixels || f.width<=0 || f.height<=0 || f.width>8192 || f.height>8192 ||
       f.pitch<f.width*4 || f.pitch%4 || draw.destination.w<0 || draw.destination.h<0)return false;
    if(!draw.opacity || !draw.destination.w || !draw.destination.h)continue;
#if !FREEJ_NATIVE_GPU_EFFECTS
    if (!draw.effects.empty()) { work.fallback="gpu-effects-disabled";return false; }
#endif
    FrozenDraw frozen;
    frozen.effects=draw.effects;
    frozen.geometry.w=f.width;
    frozen.geometry.h=f.height;
    frozen.blit_type=Blit::SDL;
    frozen.blit_name=draw.operation==Operation::source_alpha?"SRCALPHA":"SDL";
    const auto &box=draw.destination;
    frozen.placement={true,box.x,box.y,box.w,box.h,int(draw.fit),draw.opacity};
    const auto placement=plan_placement(frozen,input.width,input.height,true);
    if(!placement.supported() || f.width!=box.w || f.height!=box.h) {
      work.layer=int(&draw-draws.data());
      work.sw=f.width;work.sh=f.height;work.dw=box.w;work.dh=box.h;
    }
    if(!placement.supported()){work.fallback=placement.reason;return false;}
    if(placement.empty())continue;
    recovery_bytes+=std::uint64_t(f.width)*f.height*4;
    work.fallback="recovery-budget";
    if(recovery_bytes>default_resource_budget)return false;
    work.fallback="snapshot-unavailable";
    // Previous recovery pixels are immutable. Compare the post-filter bytes,
    // never a mutable producer pointer, before reusing an upload generation.
    const auto index=input.draws.size();
    if(previous && index<previous->draws.size() && f.pitch==f.width*4) {
      const auto &old=previous->draws[index].frame;
      if(old && old->layout.width==unsigned(f.width) && old->layout.height==unsigned(f.height) &&
          !std::memcmp(old->pixels.data(),f.pixels,std::size_t(f.pitch)*f.height))
        frozen.frame=old;
    }
    if(!frozen.frame)frozen.frame=freeze(frames,f);
    if(!frozen.frame)return false;
    const auto &image=*frozen.frame;
    frozen.image={image.source_incarnation,0,image.generation,image.layout};
    input.draws.push_back(std::move(frozen));
  }
  work.fallback=nullptr;
  return true;
}
}

LiveShow::LiveShow(SDL_Window &window,std::uint64_t budget,bool deadline)
  // Two in-flight canvases, blend scratch and staged 1920x1200 layers.
    :window_(window),owner_(budget?budget:128*mib),canvas_(owner_,output,[](const char*){}) {
  const auto started=owner_.start(Mode::vulkan);
  if(owner_.state()!=DeviceState::ready)
    throw std::runtime_error(std::string("vulkan display unavailable: ")+started.stage);
  const auto epoch=owner_.generation();
  bool bound=false;
  if(owner_.claim_borrowed(epoch,&window_))
    owner_.operate(epoch,[&](auto *device) {
      // Deadline pacing already controls the cadence. FIFO acquisition can
      // block the event owner for several periods on Windows.
      if (deadline && !SDL_GetHintBoolean(SDL_HINT_RENDER_VSYNC,false)) {
        const auto mode=SDL_WindowSupportsGPUPresentMode(device,&window_,SDL_GPU_PRESENTMODE_MAILBOX)
            ?SDL_GPU_PRESENTMODE_MAILBOX:SDL_GPU_PRESENTMODE_IMMEDIATE;
        if (SDL_WindowSupportsGPUPresentMode(device,&window_,mode) &&
            SDL_SetGPUSwapchainParameters(device,&window_,SDL_GPU_SWAPCHAINCOMPOSITION_SDR,mode))
          present_mode_=mode==SDL_GPU_PRESENTMODE_MAILBOX?"mailbox":"immediate";
      }
      bound=owner_.resources(epoch).bind_window(output,&window_);
    });
  if(!bound)throw std::runtime_error(std::string("vulkan display unavailable: ")+SDL_GetError());
}

LiveShow::~LiveShow()=default;

void LiveShow::resize() {
  latest_.reset();
  retry_at_.reset();
}

freej_show::ObservedPixels LiveShow::observe(SDL_Surface &target,std::uint64_t index,
                                            std::chrono::nanoseconds timestamp,freej_show::PixelObserver observer) {
  std::uint64_t download_bytes=0;
  if(latest_) {
    const auto before=canvas_.costs().download_bytes;
    freej_engine::FrameLease frame;
    try { frame=canvas_.capture(false,true); }
    catch(const std::runtime_error&) {
      if(owner_.state()==DeviceState::ready)throw;
    }
    download_bytes=canvas_.costs().download_bytes-before;
    if(frame)return {std::move(frame),download_bytes};
    // An observer can exhaust staging space. Rebuild only this clear tick
    // from its retained post-filter bytes.
    render_frozen(target,*latest_);
  }
  return {freej_show::copy_show_pixels(target,index,timestamp,observer),download_bytes};
}

void LiveShow::render_cpu(SDL_Surface &target,std::span<const freej_mixer::Draw> draws,bool clear) {
  if(clear && !SDL_ClearSurface(&target,0,0,0,1))
    throw std::runtime_error(std::string("clear show surface: ")+SDL_GetError());
  if(const auto *failure=mixer_.render(&target,draws))throw std::runtime_error(failure);
}

void LiveShow::render_frozen(SDL_Surface &target,const CanvasInput &input) {
  std::vector<freej_mixer::Draw> draws;
  draws.reserve(input.draws.size());
  for(const auto &frozen:input.draws) {
    const auto &frame=*frozen.frame;
    const auto &place=frozen.placement;
    draws.push_back({{const_cast<std::uint32_t*>(frame.pixels.data()),int(frame.layout.width),
        int(frame.layout.height),int(frame.layout.stride_bytes)},
        {place.x,place.y,place.width,place.height},LayoutFit(place.fit),place.opacity,
        frozen.blit_name=="SRCALPHA"?Operation::source_alpha:Operation::sdl,255,frozen.effects});
  }
  render_cpu(target,draws,true);
}

LiveShow::Attempt LiveShow::present(const CanvasInput &input) {
  try {
    obs::Phase submit(obs::Stage::cpu_submit);
    if(!canvas_.begin(input) || !canvas_.submit()) {
      canvas_.abort();
      return owner_.state()==DeviceState::ready?Attempt::refused:Attempt::failed;
    }
  } catch(const std::runtime_error&) {
    return Attempt::failed;
  }
  return present_committed(Clock::now());
}

LiveShow::Attempt LiveShow::present_committed(Clock::time_point now) {
  obs::Phase presenting(obs::Stage::present);
  const auto token=canvas_.committed();
  auto result=ResourcePool::Present::failed;
  try {
    owner_.operate(token.epoch,[&](auto*) {
      result=owner_.resources(token.epoch).present_contained(token,&window_);
    });
  } catch(const std::runtime_error&) {
    return Attempt::failed;
  }
  if(result==ResourcePool::Present::deferred) {
    retry_at_=now+std::chrono::milliseconds(16);
    return Attempt::deferred;
  }
  retry_at_.reset();
  return result==ResourcePool::Present::submitted?Attempt::presented:Attempt::failed;
}

void LiveShow::retire() {
  retry_at_.reset();
  canvas_.close();
  owner_.retire();
}

std::optional<LiveShow::Display> LiveShow::retry(Clock::time_point now) {
  if(!retry_at_ || now<*retry_at_)return {};
  const auto result=present_committed(now);
  if(result==Attempt::deferred)return Display::deferred;
  if(result==Attempt::presented)return Display::presented;
  retire();
  throw std::runtime_error("vulkan display failed");
}

LiveShow::Display LiveShow::render(SDL_Surface &target,const Sample &sample,
                                   bool clear,bool cpu_required,std::chrono::nanoseconds timestamp) {
  const auto draws=sample();
  // A newer sampled tick supersedes any presentation-only retry.
  retry_at_.reset();
  CanvasInput input;
  input.width=target.w;
  input.height=target.h;
  input.clear=true;
  input.opaque_clear=true;
  input.linear_placement=true;
  input.timestamp=timestamp;

  const auto before=canvas_.costs();
  const auto spatial=owner_.spatial_stats();
  obs::LiveWork work;
  work.gpu=true;
  work.compositor="cpu";
  work.fallback=!clear?"history-required":cpu_required?"cpu-observer":"owner-unavailable";
  const auto report=[&](Display display) {
    obs::live([&](auto &frame) {
      const auto &after=canvas_.costs();
      work.presenter=display==Display::cpu?nullptr:display==Display::deferred?"deferred":"vulkan";
      if (display!=Display::cpu) work.present_mode=present_mode_;
      work.upload_bytes=after.upload_bytes-before.upload_bytes;
      work.uploads=after.upload_calls-before.upload_calls;
      work.hits=after.upload_cache_hits-before.upload_cache_hits;
      work.effect_draws=owner_.spatial_stats().draws-spatial.draws;
      work.draws=after.gpu_draws-before.gpu_draws+work.effect_draws;
      work.submit_ns=after.submit_record_ns-before.submit_record_ns;
      work.filters=frame.filters;
      frame=work;
    });
    return display;
  };
  Attempt result=Attempt::refused;
  const bool frozen=owner_.state()==DeviceState::ready && clear && !cpu_required && prepare(input,draws,work,latest_);
  if(frozen) {
    for(auto &draw:input.draws)draw.image.epoch=owner_.generation();
    result=present(input);
    if(result==Attempt::presented || result==Attempt::deferred) {
      latest_=std::move(input);
      work.compositor="vulkan";
      return report(result==Attempt::presented?Display::presented:Display::deferred);
    }
  }

  if(frozen)work.fallback=canvas_.reason();
  for (const auto &draw : draws)
    for (const auto &effect : draw.effects)
      if (effect.route==freej_engine::LiveEffect::Route::gpu)
        throw std::runtime_error(std::string("required gpu: filter unavailable: ")+work.fallback);
  // Resolve the previous clear tick only when this one needs its pixels.
  // Both attempts use the outputs of the single sampling and filtering pass.
  if(!clear && latest_)render_frozen(target,*latest_);
  if(frozen)render_frozen(target,input);
  else render_cpu(target,draws,clear);
  latest_.reset();
  if(result==Attempt::refused && owner_.state()==DeviceState::ready) {
    input.draws.clear();
    freej_engine::FrameStore frames;
    if(std::uint64_t(target.w)*target.h*4<=default_resource_budget)
      input.picture=freeze(frames,{target.pixels,target.w,target.h,target.pitch});
    if(input.picture) {
      result=present(input);
      if(result==Attempt::presented)return report(Display::presented);
      if(result==Attempt::deferred)return report(Display::deferred);
    }
  }

  // No renderer or CPU window surface competes with the borrowed claim.
  retire();
  if(result==Attempt::failed)throw std::runtime_error("vulkan display failed");
  return report(Display::cpu);
}

#ifdef FREEJ_GPU_TESTING
void LiveShow::test_pool(const std::function<void(ResourcePool&,FrameToken)> &work) {
  owner_.operate(owner_.generation(),[&](auto*){work(owner_.resources(owner_.generation()),canvas_.committed());});
}
#endif
}
