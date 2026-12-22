#include "live.h"
#include "replay.h"
#include "../engine/live_viewport.h"
#include <screen.h>
#include <sdl_screen.h>
#include <map>
#include <stdexcept>
#include <cstring>
#include <optional>
#include <string_view>

namespace freej_gpu {
namespace {
Mode requested_mode=Mode::vulkan;
std::atomic<bool> had_error{false};
#ifdef FREEJ_GPU_TESTING
bool auto_qualified=false,fail_next_claim=false;
#endif
struct Output {
  std::shared_ptr<DeviceOwner> device;
  DeviceOwner &owner;
  const std::uint64_t identity;
  Output(std::shared_ptr<DeviceOwner> value,std::uint64_t id)
      :device(std::move(value)),owner(*device),identity(id) {}
  std::unique_ptr<HistoryCanvas> canvas;
  SDL_Window *window=nullptr; // Borrowed; SdlScreen destroys it after detach.
  bool claimed=false,clear=false;
  bool software=false,cpu_pending=false;
  freej_engine::FrameStore software_frames;
  freej_engine::FrameLease last_software;
  std::chrono::nanoseconds timestamp{};
  std::uint64_t cpu_composites=0;
  Mode mode=requested_mode;
  bool cpu_device=false;
  bool cpu_picture=false;
  std::string reason,fatal;
  std::uint64_t frames=0,presented_frame=0,transitions=0,cached_revision=0;
  std::uint64_t committed_frame=0;
  bool busy=false;
  std::optional<CanvasInput> pending_display;
  freej_engine::FrameLease cached;
  std::optional<CanvasInput> frozen;
  freej_engine::FrameLease recovery_base;
  bool recovery_blank=false;
#ifdef FREEJ_GPU_TESTING
  std::optional<std::chrono::nanoseconds> test_timestamp;
  LiveFault fault=LiveFault::none;
  std::function<void()> after_freeze;
#endif
  std::uint64_t presents=0,deferred=0;
  ~Output() {
    if(canvas)notice("GPU live closed frames=%llu presents=%llu draws=%llu cpu_frames=%llu",
        static_cast<unsigned long long>(frames),static_cast<unsigned long long>(presents),
        static_cast<unsigned long long>(canvas->costs().gpu_draws),static_cast<unsigned long long>(cpu_composites));
    canvas.reset();
    owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation()).detach(identity);});
    if(claimed)owner.release_borrowed(owner.generation(),window);
  }
};
// Native thread only, including destruction. No map access from a worker.
std::map<ViewPort*,std::unique_ptr<Output>> outputs;
std::weak_ptr<DeviceOwner> live_device;
std::uint64_t next_output=0;
std::chrono::nanoseconds now() {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch());
}
void transition(Output &out,const char *reason) {
  if(out.reason==reason)return;
  out.reason=reason;++out.transitions;
  notice("GPU live transition=%s requested=%s frame=%llu",reason,mode_name(out.mode),
         static_cast<unsigned long long>(out.frames));
}
// Only GPU planning/recording/materialization belongs in this boundary. CPU
// blitters, producers and script callbacks must propagate without retry.
template<class Work> bool gpu_attempt(Output &out,const char *stage,Work work) {
  try {work();return true;}
  catch(const std::exception &failure) {
    if(out.mode!=Mode::automatic || out.owner.state()==DeviceState::ready)
      throw std::runtime_error(std::string("GPU live ")+stage+": "+failure.what());
    error("GPU live %s failed: %.160s",stage,failure.what());
    return false;
  }
}
void copy_surface(ViewPort &screen,const freej_engine::FrameLease &frame) {
  if(!frame || frame->layout.width!=screen.geo.w || frame->layout.height!=screen.geo.h)
    throw std::runtime_error("GPU live CPU snapshot extent");
  auto *surface=static_cast<SdlScreen&>(screen).sdl_screen;
  for(unsigned y=0;y<screen.geo.h;++y)
    std::memcpy(static_cast<unsigned char*>(surface->pixels)+y*surface->pitch,
                frame->pixels.data()+y*screen.geo.w,std::size_t(screen.geo.w)*4);
}
void cpu_window(Output &out,ViewPort &screen,freej_engine::FrameLease frame,const char *why) {
  if(!frame)throw std::runtime_error("GPU live lost committed presentation");
  copy_surface(screen,frame);out.cached=std::move(frame);out.last_software=out.cached;
  out.cpu_picture=out.canvas->picture_presented();
  if((out.canvas->committed() || out.canvas->capture()!=out.cached) &&
     !out.canvas->commit_cpu(out.cached,out.cpu_picture))
    throw std::runtime_error("GPU live CPU recovery commit failed");
  out.canvas->close();
  out.owner.operate(out.owner.generation(),[&](auto*){out.owner.resources(out.owner.generation()).detach(out.identity);});
  if(out.claimed)out.owner.release_borrowed(out.owner.generation(),out.window);
  out.claimed=false;out.cpu_device=true;
  transition(out,why);
}
void upload_cpu(Output &out,ViewPort &screen,freej_engine::FrameLease frame,bool picture) {
  if(!out.canvas->commit_cpu(frame,picture))throw std::runtime_error("GPU live CPU commit failed");
  CanvasInput seed;seed.width=screen.geo.w;seed.height=screen.geo.h;seed.timestamp=frame->timestamp;seed.presentation_seed=true;
  bool begun=false,submitted=false;
  const bool attempted=gpu_attempt(out,"CPU upload",[&]{
    begun=out.canvas->begin(seed);if(begun)submitted=out.canvas->submit();
  });
  const std::string_view reason=out.canvas->reason();
  if(!begun && (reason=="queue-full" || reason=="byte-budget")) {
    // Admission has not recorded a command. Keep the CPU result and release
    // the claim before switching this output to the window surface.
    cpu_window(out,screen,std::move(frame),"resource-pressure");return;
  }
  if(!attempted || !begun || !submitted) {
    if(out.mode!=Mode::automatic)throw std::runtime_error("GPU live CPU upload failed");
    cpu_window(out,screen,std::move(frame),"device-cpu-upload");return;
  }
  out.cached=std::move(frame);out.cached_revision=out.canvas->revision();
}
void cpu_frame(Output &out,ViewPort &screen,const CanvasInput &input,const char *why) {
  freej_engine::FrameLease base;
  if(out.cpu_device) {
    if(!input.clear && out.cached && out.cached->layout.width==input.width && out.cached->layout.height==input.height &&
       !(out.cpu_picture && !input.picture))base=out.cached;
  } else {
#ifdef FREEJ_GPU_TESTING
    out.owner.operate(out.owner.generation(),[&](auto*){
      auto &pool=out.owner.resources(out.owner.generation());
      if(out.fault==LiveFault::base_wait)pool.fail_wait_for_test();
      if(out.fault==LiveFault::base_exception)pool.throw_read_for_test();
    });
    if(out.fault==LiveFault::base_wait || out.fault==LiveFault::base_exception)out.fault=LiveFault::none;
#endif
    gpu_attempt(out,"CPU history",[&]{base=out.canvas->cpu_base(input);});
    if(!base) {
      if(out.mode!=Mode::automatic)throw std::runtime_error("GPU live forced CPU history failure");
      if(out.owner.state()==DeviceState::ready)out.owner.lose();
      out.canvas->lost(out.owner.generation());
      base=out.canvas->cpu_base(input);
      if(!base)throw std::runtime_error("GPU live failed CPU history materialization");
    }
  }
  auto frame=replay_cpu(input,base);++out.cpu_composites;
  if(out.cpu_device){copy_surface(screen,frame);out.cached=std::move(frame);out.last_software=out.cached;out.cpu_picture=bool(input.picture);}
  else upload_cpu(out,screen,std::move(frame),bool(input.picture));
  out.clear=false;transition(out,why);
}
void recover_committed(Output &out,ViewPort &screen,freej_engine::FrameLease frame,const char *why) {
  // An encoder may have materialized this exact revision before presentation
  // lost the device. It is the completed output, never a previous-frame base.
  if(!frame)frame=out.canvas->retained_cpu();
  if(!frame) {
    if(!out.frozen)throw std::runtime_error("GPU live missing frozen recovery frame");
    freej_engine::FrameLease base=out.recovery_base;
    if(!base && !out.recovery_blank) {
      if(out.owner.state()==DeviceState::ready)out.owner.lose();
      out.canvas->lost(out.owner.generation());
      base=out.canvas->cpu_base(*out.frozen);
      if(!base)throw std::runtime_error("GPU live recovery history unavailable");
    }
    frame=replay_cpu(*out.frozen,base);++out.cpu_composites;
    if(!out.canvas->commit_cpu(frame,bool(out.frozen->picture)))
      throw std::runtime_error("GPU live recovery commit failed");
  }
  cpu_window(out,screen,std::move(frame),why);
}
void observe_busy(Output &out,ViewPort &screen) {
  if(!out.busy)return;
  // An explicit CPU consumer needs this tick, even when display admission was
  // skipped. Use the already frozen inputs; never advance the producer again.
  CanvasInput input;
  if(out.pending_display)input=*out.pending_display;
  else {input.width=screen.geo.w;input.height=screen.geo.h;input.clear=true;input.timestamp=now();}
  cpu_frame(out,screen,input,"cpu-consumer-pressure");
  out.busy=false;out.pending_display.reset();out.committed_frame=out.frames;
}
freej_engine::FrameLease materialize(Output &out,ViewPort &screen,bool exposed) {
  if(out.cpu_device)return out.cached;
  auto frame=out.cached_revision==out.canvas->revision()?out.cached:out.canvas->retained_cpu();
  if(frame)return frame;
#ifdef FREEJ_GPU_TESTING
  out.owner.operate(out.owner.generation(),[&](auto*){
    auto &pool=out.owner.resources(out.owner.generation());
    if(out.fault==LiveFault::snapshot_wait)pool.fail_wait_for_test();
    if(out.fault==LiveFault::snapshot_exception)pool.throw_read_for_test();
  });
  if(out.fault==LiveFault::snapshot_wait || out.fault==LiveFault::snapshot_exception)out.fault=LiveFault::none;
#endif
  const bool attempted=gpu_attempt(out,exposed?"mutable snapshot":"snapshot",[&]{frame=out.canvas->capture(true);});
  if(!frame) {
    if(out.mode!=Mode::automatic)throw std::runtime_error("GPU live forced snapshot failure");
    const char *why=exposed?(attempted?"expose-failure":"expose-exception"):
        (attempted?"snapshot-failure":"snapshot-exception");
    recover_committed(out,screen,{},why);frame=out.cached;
  }
  if(!frame)throw std::runtime_error("GPU live snapshot recovery produced no frame");
  return frame;
}
void blank_if_needed(Output &out,ViewPort &screen) {
  if(out.cpu_device)return;
  if(out.canvas->width()==screen.geo.w && out.canvas->height()==screen.geo.h && !out.clear)return;
  CanvasInput in;in.width=screen.geo.w;in.height=screen.geo.h;in.clear=true;in.timestamp=now();
  out.frozen=in;out.recovery_base.reset();out.recovery_blank=true;
#ifdef FREEJ_GPU_TESTING
  if(out.fault==LiveFault::encode_exception) {
    out.owner.operate(out.owner.generation(),[&](auto*){out.owner.resources(out.owner.generation()).throw_encode_for_test();});
    out.fault=LiveFault::none;
  }
#endif
  bool submitted=false;
  gpu_attempt(out,"clear/resize",[&]{submitted=out.canvas->begin(in)&&out.canvas->submit();});
  if(!submitted) {
    if(out.mode!=Mode::automatic)throw std::runtime_error("GPU live observation clear/resize failed");
    // The failed submission did not advance revision_. Any retained snapshot
    // is the old nonblank canvas, not the clear/resize being requested now.
    auto blank=replay_cpu(in,{});++out.cpu_composites;
    if(!out.canvas->commit_cpu(blank,false))throw std::runtime_error("GPU live clear recovery commit failed");
    cpu_window(out,screen,std::move(blank),"device-clear");
  }
  out.clear=false;
}
void sync_software(Output &out,ViewPort &screen,bool force=false) {
  auto *surface=static_cast<SdlScreen&>(screen).sdl_screen;
  auto frame=out.software_frames.prepare(surface->pixels,
      {screen.geo.w,screen.geo.h,std::size_t(surface->pitch),freej_engine::FrameFormat::rgba32});
  if(!frame)throw std::runtime_error("GPU mutable surface extent");
  if(!force && !out.clear && out.last_software && frame->layout.width==out.last_software->layout.width &&
     frame->layout.height==out.last_software->layout.height && frame->pixels==out.last_software->pixels)return;
  out.software_frames.publish(frame);auto pending=out.software_frames.acquire();
  if(out.cpu_device){out.cached=pending;out.last_software=std::move(pending);out.clear=false;return;}
#ifdef FREEJ_GPU_TESTING
  out.owner.operate(out.owner.generation(),[&](auto*) {
    auto &pool=out.owner.resources(out.owner.generation());
    if(out.fault==LiveFault::loss)pool.fail_submit_for_test();
    if(out.fault==LiveFault::submit)pool.abort_submissions_for_test(1);
  });
  if(out.fault==LiveFault::allocation || out.fault==LiveFault::submit || out.fault==LiveFault::loss)out.fault=LiveFault::none;
#endif
  upload_cpu(out,screen,pending,false);
  out.last_software=std::move(pending);
  out.clear=false;
}
bool call(ViewPort &screen,freej_engine::LiveViewportOp op,void *arg) {
  bool handled=false;
  const auto work=[&] {
    if(op==freej_engine::LiveViewportOp::attach) {
      if(!arg || outputs.contains(&screen))return;
      if(next_output==UINT64_MAX)throw std::runtime_error("GPU output identity exhausted");
      auto device=live_device.lock();
      Observation observation;
      if(!device || device->state()!=DeviceState::ready) {
        device=std::make_shared<DeviceOwner>();observation=device->start(Mode::vulkan);
        if(device->state()==DeviceState::ready)live_device=device;
      }
      auto out=std::make_unique<Output>(std::move(device),++next_output);out->window=static_cast<SDL_Window*>(arg);
      const bool ready=out->owner.state()==DeviceState::ready;
      if(!ready && out->mode!=Mode::automatic)
        throw std::runtime_error("GPU live "+observation.stage+": "+observation.error);
      out->canvas=std::make_unique<HistoryCanvas>(out->owner,out->identity,[](const char *why){error("GPU live: %s",why);});
      if(!ready) {
        // The SDL viewport already owns its window. No GPU claim has occurred,
        // so qualified auto can retain that identity and start on CPU.
        out->owner.retire();out->cpu_device=true;
        transition(*out,("device-start-"+observation.stage).c_str());
      } else {
        bool fail_claim=false;
#ifdef FREEJ_GPU_TESTING
        fail_claim=fail_next_claim;fail_next_claim=false;
#endif
        if(!fail_claim)out->claimed=out->owner.claim_borrowed(out->owner.generation(),out->window);
        if(!out->claimed) {
          if(out->mode!=Mode::automatic)throw std::runtime_error("GPU live window claim failed");
          out->cpu_device=true;transition(*out,"window-claim");
        }
        else out->owner.operate(out->owner.generation(),[&](auto*){
          if(!out->owner.resources(out->owner.generation()).bind_window(out->identity,out->window))
            throw std::runtime_error("GPU output window binding failed");
        });
      }
      outputs.emplace(&screen,std::move(out));handled=true;return;
    }
    auto it=outputs.find(&screen);if(it==outputs.end())return;
    auto &out=*it->second;handled=true;
    try {switch(op) {
    case freej_engine::LiveViewportOp::failure:
      had_error=true;out.fatal=std::string("GPU live SDL presentation failure: ")+static_cast<const char*>(arg);break;
    case freej_engine::LiveViewportOp::check:
      if(!out.fatal.empty())throw std::runtime_error(out.fatal);
      break;
    case freej_engine::LiveViewportOp::presented_cpu:
      ++out.presents;out.presented_frame=out.committed_frame;break;
    case freej_engine::LiveViewportOp::detach: outputs.erase(it);break;
    case freej_engine::LiveViewportOp::clear:out.clear=true;out.pending_display.reset();break;
    case freej_engine::LiveViewportOp::resize:out.clear=true;out.pending_display.reset();out.last_software.reset();break;
    case freej_engine::LiveViewportOp::expose: {
      observe_busy(out,screen);
      if(out.software)break;
      if(out.cpu_device){out.software=true;break;}
      blank_if_needed(out,screen);
      auto frame=materialize(out,screen,true);
      auto *surface=static_cast<SdlScreen&>(screen).sdl_screen;
      for(unsigned y=0;y<screen.geo.h;++y)
        std::memcpy(static_cast<unsigned char*>(surface->pixels)+y*surface->pitch,
                    frame->pixels.data()+y*screen.geo.w,std::size_t(screen.geo.w)*4);
      out.software=true;break;
    }
    case freej_engine::LiveViewportOp::snapshot: {
      observe_busy(out,screen);
      if(out.software || out.cpu_device)sync_software(out,screen);else blank_if_needed(out,screen);
      freej_engine::FrameLease frame;
      if(out.software)frame=out.last_software;
      else frame=materialize(out,screen,false);
      if(!frame)throw std::runtime_error("GPU live snapshot recovery produced no frame");
      static_cast<freej_engine::LiveSnapshotV1*>(arg)->frame=std::move(frame);
      break;
    }
    case freej_engine::LiveViewportOp::compose: {
      if(out.software) {out.cpu_pending=true;handled=false;break;}
      const auto shared=std::count_if(outputs.begin(),outputs.end(),[&](const auto &entry){
        return entry.second->device==out.device && !entry.second->cpu_device;
      });
      const auto &request=*static_cast<freej_engine::LiveComposeV1*>(arg);
      CanvasInput in;in.width=screen.geo.w;in.height=screen.geo.h;in.clear=out.clear;
      in.picture=request.picture;in.timestamp=request.timestamp;
#ifdef FREEJ_GPU_TESTING
      if(out.test_timestamp){in.timestamp=*out.test_timestamp;out.test_timestamp.reset();}
#endif
      in.draws=freeze_layers(screen,out.owner.generation(),true);out.frozen=in;
      out.recovery_blank=in.clear || !out.canvas->revision() || in.width!=out.canvas->width() ||
          in.height!=out.canvas->height() || (out.canvas->picture_presented()&&!in.picture) || bool(in.picture);
      out.recovery_base=out.recovery_blank?freej_engine::FrameLease{}:out.canvas->retained_cpu();
#ifdef FREEJ_GPU_TESTING
      if(out.after_freeze){auto callback=std::move(out.after_freeze);out.after_freeze={};callback();}
#endif
      for(const auto &draw:in.draws)if(!draw.cpu_frame)
        throw std::runtime_error("GPU live unfreezable CPU input: "+draw.cpu_reason);
      if(shared>1 && !out.cpu_device && out.owner.state()==DeviceState::ready) {
        bool available=false;
        out.owner.operate(out.owner.generation(),[&](auto*){available=out.owner.resources(out.owner.generation()).available(out.identity);});
        if(!available){++out.frames;++out.deferred;out.busy=true;out.pending_display=in;transition(out,"output-busy");break;}
      }
      out.busy=false;out.pending_display.reset();
      if(out.cpu_device)cpu_frame(out,screen,in,"cpu-device");
      else {
#ifdef FREEJ_GPU_TESTING
        out.owner.operate(out.owner.generation(),[&](auto*){
          auto &pool=out.owner.resources(out.owner.generation());
          if(out.fault==LiveFault::allocation)pool.fail_allocation_after(0);
          if(out.fault==LiveFault::submit)pool.abort_submissions_for_test(1);
          if(out.fault==LiveFault::loss)pool.fail_submit_for_test();
          if(out.fault==LiveFault::pressure)pool.admission_pressure_for_test(1,false);
          if(out.fault==LiveFault::budget)pool.admission_pressure_for_test(2,true);
          if(out.fault==LiveFault::encode_exception)pool.throw_encode_for_test();
        });
#endif
        bool begun=false,submitted=false;
        const bool attempted=gpu_attempt(out,"encoding",[&]{begun=out.canvas->begin(in);if(begun)submitted=out.canvas->submit();});
        if(!submitted) {
          std::string why=attempted?out.canvas->reason():"device-exception";
          const bool unsupported=!begun && std::any_of(in.draws.begin(),in.draws.end(),[&](const auto &draw){
            return !plan_placement(draw,in.width,in.height).supported();});
#ifdef FREEJ_GPU_TESTING
          if(out.owner.state()==DeviceState::ready)out.owner.operate(out.owner.generation(),[&](auto*){
            auto &pool=out.owner.resources(out.owner.generation());pool.fail_allocation_after(-1);
          });
          if(out.fault==LiveFault::allocation || out.fault==LiveFault::submit || out.fault==LiveFault::loss ||
             out.fault==LiveFault::pressure || out.fault==LiveFault::budget || out.fault==LiveFault::encode_exception)out.fault=LiveFault::none;
#endif
          const bool pressure=!begun && (why=="queue-full" || why=="byte-budget");
          if(!unsupported && !pressure && out.mode!=Mode::automatic)throw std::runtime_error("GPU live forced device failure: "+why);
          if(out.owner.state()!=DeviceState::ready) {
            out.canvas->lost(out.owner.generation());
            auto base=out.canvas->cpu_base(in);
            auto frame=replay_cpu(in,base);++out.cpu_composites;
            cpu_window(out,screen,std::move(frame),attempted?"device-loss":"device-exception");
            out.cpu_picture=bool(in.picture);
          } else cpu_frame(out,screen,in,why.c_str());
        } else {out.cached.reset();out.cached_revision=0;transition(out,"gpu");
#ifdef FREEJ_GPU_TESTING
          if(out.fault==LiveFault::allocation || out.fault==LiveFault::submit || out.fault==LiveFault::loss)out.fault=LiveFault::none;
#endif
        }
      }
      ++out.frames;
      out.committed_frame=out.frames;
      out.clear=false;break;
    }
    case freej_engine::LiveViewportOp::composed:
      if(out.cpu_pending){out.cpu_pending=false;++out.cpu_composites;sync_software(out,screen,true);++out.frames;out.committed_frame=out.frames;}
      break;
    case freej_engine::LiveViewportOp::present: {
      if(!out.fatal.empty())throw std::runtime_error(out.fatal);
      if(out.busy)break; // Keep pending clear/resize and the last committed fence intact.
      if(out.cpu_device){sync_software(out,screen);handled=false;break;}
      if(out.software)sync_software(out,screen);else blank_if_needed(out,screen);
      if(out.cpu_device){handled=false;break;}
      if(!out.canvas->committed())break;
      ResourcePool::Present result=ResourcePool::Present::failed;
      const bool attempted=gpu_attempt(out,"presentation",[&]{
#ifdef FREEJ_GPU_TESTING
      if(out.fault==LiveFault::present || out.fault==LiveFault::present_loss || out.fault==LiveFault::present_readback){
        const auto fault=out.fault;out.fault=LiveFault::none;
        if(fault==LiveFault::present_loss)out.owner.lose();
        if(fault==LiveFault::present_readback)out.owner.operate(out.owner.generation(),[&](auto*){out.owner.resources(out.owner.generation()).fail_wait_for_test();});
      }
      else
#endif
      out.owner.operate(out.owner.generation(),[&](auto*){
#ifdef FREEJ_GPU_TESTING
        if(out.fault==LiveFault::present_exception){out.fault=LiveFault::none;out.owner.resources(out.owner.generation()).throw_present_for_test();}
#endif
        result=out.owner.resources(out.owner.generation()).present(out.canvas->committed(),out.window);
      });
      });
      if(result==ResourcePool::Present::failed) {
        if(out.mode!=Mode::automatic){out.fatal="GPU live forced present failure";throw std::runtime_error(out.fatal);}
        auto committed=out.cached_revision==out.canvas->revision()?out.cached:freej_engine::FrameLease{};
        if(!committed && out.owner.state()==DeviceState::ready)
          gpu_attempt(out,"presentation snapshot",[&]{committed=out.canvas->capture(true);});
        recover_committed(out,screen,std::move(committed),attempted?"present-failure":"present-exception");handled=false;break;
      }
      if(result==ResourcePool::Present::submitted) {
        if(!out.presents)notice("GPU live used=vulkan stage=present generation=%llu",
                               static_cast<unsigned long long>(out.owner.generation()));
        ++out.presents;
        out.presented_frame=out.committed_frame;
      } else ++out.deferred;
      break;
    }
    case freej_engine::LiveViewportOp::attach:break;
    }} catch(const std::exception &failure) {
      if(op!=freej_engine::LiveViewportOp::detach && op!=freej_engine::LiveViewportOp::check)
        out.fatal=std::string("GPU live operation failed: ")+failure.what();
      throw;
    }
  };
  bool dispatched=false;
  const bool metadata=op==freej_engine::LiveViewportOp::detach || op==freej_engine::LiveViewportOp::check ||
      op==freej_engine::LiveViewportOp::presented_cpu || op==freej_engine::LiveViewportOp::failure;
  try {dispatched=metadata && DeviceOwner::is_native_thread()?(work(),true):DeviceOwner::dispatch(work);}
  catch(...){if(op!=freej_engine::LiveViewportOp::detach)had_error=true;throw;}
  if(!dispatched && op==freej_engine::LiveViewportOp::present)return true;
  if(!dispatched){had_error=true;throw std::runtime_error("GPU live native viewport dispatch unavailable");}
  return handled;
}
}
bool live_failed(){return had_error.load();}
bool compose_live_picture(ViewPort &screen,freej_engine::FrameLease frame,std::chrono::nanoseconds timestamp) {
  if(!DeviceOwner::is_native_thread())throw std::logic_error("native immutable output submission required");
  if(!freej_engine::live_cpu_access.empty())throw std::logic_error("GPU operation while a viewport surface is locked");
  if(!outputs.contains(&screen))return false;
  if(!frame || frame->layout.width!=screen.geo.w || frame->layout.height!=screen.geo.h)return false;
  freej_engine::LiveComposeV1 request{std::move(frame),timestamp};
  return call(screen,freej_engine::LiveViewportOp::compose,&request);
}
void enable_live(Mode mode) {
  if(!DeviceOwner::is_native_thread())throw std::logic_error("GPU live registration requires native owner");
  if(mode==Mode::automatic) {
#ifdef FREEJ_GPU_TESTING
    if(!auto_qualified)
#endif
      throw std::logic_error("GPU live automatic selection is not qualified");
  }
  requested_mode=mode;
  static const freej_engine::LiveViewportHooksV1 hooks{call};
  freej_engine::register_live_viewport_v1(&hooks);
}
#ifdef FREEJ_GPU_TESTING
void enable_auto_live_for_test(){auto_qualified=true;enable_live(Mode::automatic);}
void hold_live_output_for_test(ViewPort &screen,bool held){DeviceOwner::dispatch([&]{
  auto &out=*outputs.at(&screen);out.owner.operate(out.owner.generation(),[&](auto*){
    out.owner.resources(out.owner.generation()).hold_output_for_test(out.identity,held);
  });
});}
bool crossed_live_present_for_test(ViewPort &source,ViewPort &destination){
  bool rejected=false;
  DeviceOwner::dispatch([&]{
    auto &out=*outputs.at(&source);auto &other=*outputs.at(&destination);
    out.owner.operate(out.owner.generation(),[&](auto*){
      rejected=out.owner.resources(out.owner.generation()).present(out.canvas->committed(),other.window)==ResourcePool::Present::failed;
    });
  });return rejected;
}
void after_freeze_for_test(ViewPort &screen,std::function<void()> callback){DeviceOwner::dispatch([&]{outputs.at(&screen)->after_freeze=std::move(callback);});}
void claim_fault_for_test(){fail_next_claim=true;}
void fault_live_for_test(ViewPort &screen,LiveFault fault){DeviceOwner::dispatch([&]{outputs.at(&screen)->fault=fault;});}
void stamp_live_for_test(ViewPort &screen,std::chrono::nanoseconds value) {
  DeviceOwner::dispatch([&]{outputs.at(&screen)->test_timestamp=value;});
}
void defer_live_for_test(ViewPort &screen,int mode) {
  DeviceOwner::dispatch([&]{
    auto &out=*outputs.at(&screen);
    out.owner.operate(out.owner.generation(),[&](auto*){out.owner.resources(out.owner.generation()).defer_present_for_test(mode);});
  });
}
#endif
freej_engine::FrameLease capture_live(ViewPort &screen) {
  freej_engine::FrameLease result;
  DeviceOwner::dispatch([&]{auto it=outputs.find(&screen);if(it!=outputs.end())
    result=it->second->cpu_device?it->second->cached:it->second->canvas->capture(false,true);});
  return result;
}
LiveStats live_stats(ViewPort &screen) {
  LiveStats stats;
  DeviceOwner::dispatch([&]{auto it=outputs.find(&screen);if(it!=outputs.end()) {
    auto &out=*it->second;stats={out.presents,out.deferred,out.canvas->costs(),out.cpu_composites,
      out.frames,out.presented_frame,out.transitions,out.cpu_device,out.reason,out.fatal};
    stats.device_epoch=out.owner.generation();stats.output_identity=out.identity;
    stats.committed_serial=out.canvas->committed().serial;
    stats.held_signals=out.owner.resource_stats().held_signals;
  }});
  return stats;
}
}
