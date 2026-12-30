#include "live.h"
#include "qualification.h"
#include "auto_workload.h"
#include "record_live.h"
#include "replay.h"
#include "picture_render.h"
#include "picture_operation.h"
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
Observation requested_qualification;
Observation attached_identity;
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
  Observation qualification=requested_qualification;
  bool cpu_device=false;
  bool cpu_picture=false;
  std::string reason,fatal;
  std::uint64_t frames=0,presented_frame=0,transitions=0,cached_revision=0;
  std::uint64_t committed_frame=0;
  std::uint64_t graph_identity=0;
  std::shared_ptr<freej_engine::PictureScreenState> picture;
  std::uint64_t graph_serial=0,graph_epoch=0;
  bool graph_picture=false;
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
    if(graph_identity)owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation()).detach(graph_identity);});
    owner.operate(owner.generation(),[&](auto*){owner.resources(owner.generation()).detach(identity);});
    if(claimed)owner.release_borrowed(owner.generation(),window);
  }
};
bool automatic_allowed(const Output& out,AutoWorkload workload) {
  if(out.mode!=Mode::automatic)return true;
#ifdef FREEJ_GPU_TESTING
  if(auto_qualified)return true; // Existing recovery fixtures; never in production.
#endif
  return decide_auto(out.qualification,workload).eligible;
}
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
void cpu_frame(Output &out,ViewPort &screen,const CanvasInput &input,const char *why,bool retire_gpu=false) {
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
  if(retire_gpu) {
    cpu_window(out,screen,std::move(frame),why);
    out.cpu_picture=bool(input.picture);
  } else if(out.cpu_device) {
    copy_surface(screen,frame);out.cached=std::move(frame);out.last_software=out.cached;out.cpu_picture=bool(input.picture);
  } else upload_cpu(out,screen,std::move(frame),bool(input.picture));
  out.clear=false;transition(out,why);
}
void recover_committed(Output &out,ViewPort &screen,freej_engine::FrameLease frame,const char *why) {
  // An encoder may have materialized this exact revision before presentation
  // lost the device. It is the completed output, never a previous-frame base.
  if(!frame)frame=out.canvas->retained_cpu();
  if(!frame && out.graph_picture) {
    auto state=out.picture->snapshot();
    if(state.committed.valid(screen.geo.w,screen.geo.h))frame=state.committed.cpu;
    if(!frame) {out.picture->retire({});out.graph_picture=false;CanvasInput fresh;fresh.width=screen.geo.w;fresh.height=screen.geo.h;fresh.clear=true;fresh.draws=freeze_layers(screen,out.owner.generation(),true);frame=replay_cpu(fresh,{});}
  }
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
// Native owner only. A worker hands off immutable CPU bytes through the state;
// it never dispatches a GPU operation while the owner may be joining it.
void refresh_picture(Output &out,ViewPort &screen,bool restore=true) {
  if(!out.picture)return;
  auto state=out.picture->snapshot();
  if(state.pending.serial) {
    auto image=state.pending;
    if(!image.valid(screen.geo.w,screen.geo.h))out.picture->discard(image.serial);
    else {
      bool available=out.cpu_device || out.owner.state()!=DeviceState::ready;
      if(!out.cpu_device)picture_operation(out.owner,out.owner.generation(),[&](auto*){available=out.owner.resources(out.owner.generation()).available(out.identity);});
      if(available) {
        // CPU graph frames are native ARGB words, with hidden RGB preserved.
        CanvasInput picture_input;picture_input.width=screen.geo.w;picture_input.height=screen.geo.h;picture_input.clear=true;
        if(out.cpu_device) {
          copy_surface(screen,image.cpu);out.cached=image.cpu;out.last_software=image.cpu;out.cpu_picture=true;
        } else if(!automatic_allowed(out,auto_workload(picture_input,outputs.size(),true))) {
          cpu_window(out,screen,image.cpu,"qualification-features");out.cpu_picture=true;
        } else if(out.owner.state()!=DeviceState::ready) {
          cpu_window(out,screen,image.cpu,"picture-output-device");out.cpu_picture=true;
        } else {
          FrameToken reserved;bool committed=false;const char *admission="picture-output-unavailable";
          try {
            picture_operation(out.owner,out.owner.generation(),[&](auto*){
              auto &pool=out.owner.resources(out.owner.generation());
              std::uint64_t upload_bytes=image.cpu->pixels.size()*8;
#ifdef FREEJ_GPU_TESTING
              if(out.fault==LiveFault::graph_upload_budget){out.fault=LiveFault::none;upload_bytes=UINT64_MAX;}
              if(out.fault==LiveFault::graph_reservation){out.fault=LiveFault::none;pool.admission_pressure_for_test(1,false);}
#endif
              auto result=pool.begin(out.identity,screen.geo.w,screen.geo.h,false,{},false,2,ResourcePool::Target::history);
              reserved=result.token;admission=result.reason;
              if(reserved && !pool.graph_upload_budget(upload_bytes,1)){
                pool.cancel(reserved);reserved={};admission="picture-output-budget";
              }
            });
            if(!reserved) {cpu_window(out,screen,image.cpu,admission);out.cpu_picture=true;}
            else {
            GraphTextureInput input;input.cpu.frame=image.cpu;
            input.cpu.image={image.cpu->source_incarnation,out.owner.generation(),image.cpu->generation,image.cpu->layout};
            committed=out.canvas->commit_picture(std::move(input),reserved,screen.geo.w,screen.geo.h,image.cpu->timestamp);
            }
          } catch(...) {if(reserved)picture_operation(out.owner,reserved.epoch,[&](auto*){out.owner.resources(reserved.epoch).cancel(reserved);});throw;}
          if(reserved && !committed){picture_operation(out.owner,reserved.epoch,[&](auto*){out.owner.resources(reserved.epoch).cancel(reserved);});throw std::runtime_error("CPU picture upload failed");}
          if(reserved){out.cached.reset();out.cached_revision=0;}
        }
        if(out.picture->clear_legacy)out.picture->clear_legacy(screen);
        out.picture->commit(image);out.graph_picture=true;out.graph_serial=image.serial;out.graph_epoch=out.owner.generation();
        out.busy=false;out.pending_display.reset();out.frozen.reset();out.recovery_base.reset();out.recovery_blank=true;
        out.clear=false;out.software=false;out.cpu_pending=false;++out.frames;out.committed_frame=out.frames;
        state=out.picture->snapshot();
      }
    }
  }
  if(!out.graph_picture)return;
  if(state.committed.serial==out.graph_serial && state.committed.valid(screen.geo.w,screen.geo.h) &&
      (out.cpu_device || (out.graph_epoch==out.owner.generation() &&
      screen.geo.w==out.canvas->width() && screen.geo.h==out.canvas->height())))return;
  // Retire into a fresh ordinary stack, even with no clear flag or layers.
  out.picture->retire_serial(out.graph_serial);
  out.graph_picture=false;out.clear=true;out.busy=false;out.pending_display.reset();
  if(!restore) {
    if(out.software)SDL_FillSurfaceRect(static_cast<SdlScreen&>(screen).sdl_screen,nullptr,0);
    return;
  }
  CanvasInput fresh;fresh.width=screen.geo.w;fresh.height=screen.geo.h;fresh.clear=true;fresh.timestamp=now();
  fresh.draws=freeze_layers(screen,out.owner.generation(),true);
  out.frozen=fresh;out.recovery_base.reset();out.recovery_blank=true;
  cpu_frame(out,screen,fresh,"picture-retired");
  if(out.software)copy_surface(screen,out.cached?out.cached:out.canvas->retained_cpu());
  out.clear=false;++out.frames;out.committed_frame=out.frames;
}
void blank_if_needed(Output &out,ViewPort &screen) {
  if(out.cpu_device || out.graph_picture)return;
  if(out.canvas->width()==screen.geo.w && out.canvas->height()==screen.geo.h && !out.clear)return;
  CanvasInput in;in.width=screen.geo.w;in.height=screen.geo.h;in.clear=true;in.timestamp=now();
  out.frozen=in;out.recovery_base.reset();out.recovery_blank=true;
  if(!automatic_allowed(out,auto_workload(in,outputs.size()))) {
    auto blank=replay_cpu(in,{});++out.cpu_composites;
    cpu_window(out,screen,std::move(blank),"qualification-features");return;
  }
#ifdef FREEJ_GPU_TESTING
  if(out.fault==LiveFault::encode_exception) {
    out.owner.operate(out.owner.generation(),[&](auto*){out.owner.resources(out.owner.generation()).throw_encode_for_test();});
    out.fault=LiveFault::none;
  }
#endif
  bool begun=false,submitted=false;
  const bool attempted=gpu_attempt(out,"clear/resize",[&]{begun=out.canvas->begin(in);if(begun)submitted=out.canvas->submit();});
  if(!submitted) {
    const std::string_view reason=out.canvas->reason();
    const bool pressure=attempted && !begun && (reason=="byte-budget" || reason=="queue-full");
    if(!pressure && out.mode!=Mode::automatic)throw std::runtime_error("GPU live observation clear/resize failed");
    // The failed submission did not advance revision_. Any retained snapshot
    // is the old nonblank canvas, not the clear/resize being requested now.
    auto blank=replay_cpu(in,{});++out.cpu_composites;
    if(!out.canvas->commit_cpu(blank,false))throw std::runtime_error("GPU live clear recovery commit failed");
    cpu_window(out,screen,std::move(blank),pressure?"resource-pressure":"device-clear");
  }
  out.clear=false;
}
void sync_software(Output &out,ViewPort &screen,bool force=false) {
  auto *surface=static_cast<SdlScreen&>(screen).sdl_screen;
  const std::size_t row=std::size_t(screen.geo.w)*4;
  if(!force && !out.clear && out.last_software && surface->pixels && surface->pitch>0 &&
     std::size_t(surface->pitch)>=row && out.last_software->layout.width==screen.geo.w &&
     out.last_software->layout.height==screen.geo.h) {
    const auto *pixels=static_cast<const unsigned char*>(surface->pixels);
    const auto *previous=reinterpret_cast<const unsigned char*>(out.last_software->pixels.data());
    unsigned y=0;
    for(;y<screen.geo.h;++y)
      if(std::memcmp(previous+y*row,pixels+std::size_t(y)*surface->pitch,row)!=0)break;
    if(y==screen.geo.h)return;
  }
  auto frame=out.software_frames.prepare(surface->pixels,
      {screen.geo.w,screen.geo.h,std::size_t(surface->pitch),freej_engine::FrameFormat::rgba32});
  if(!frame)throw std::runtime_error("GPU mutable surface extent");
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
  // on_host can be serviced by a worker. Such a caller uses the preplanned CPU
  // graph; it must never move JS work or block awaiting a different GPU owner.
  if(op==freej_engine::LiveViewportOp::picture_graph && !DeviceOwner::is_native_thread())return false;
  bool handled=false;
  const auto work=[&] {
    if(op==freej_engine::LiveViewportOp::attach) {
      if(!arg || outputs.contains(&screen))return;
      if(next_output==UINT64_MAX)throw std::runtime_error("GPU output identity exhausted");
      auto device=live_device.lock();
      Observation observation=attached_identity;
      if(!device || device->state()!=DeviceState::ready) {
        Mode creation=requested_mode;
#ifdef FREEJ_GPU_TESTING
        if(auto_qualified)creation=Mode::vulkan;
#endif
        device=std::make_shared<DeviceOwner>();observation=device->start(creation);
        attached_identity=observation;
        if(device->state()==DeviceState::ready)live_device=device;
      }
      auto out=std::make_unique<Output>(std::move(device),++next_output);out->window=static_cast<SDL_Window*>(static_cast<freej_engine::LiveAttachV1*>(arg)->window);
      out->picture=static_cast<freej_engine::LiveAttachV1*>(arg)->picture;
      bool identity_rejected=out->mode==Mode::automatic && !same_qualified_device(out->qualification,observation);
#ifdef FREEJ_GPU_TESTING
      if(auto_qualified)identity_rejected=false;
#endif
      if(!identity_rejected && out->mode==Mode::automatic){observation.draw_verified=out->qualification.draw_verified;out->qualification=observation;}
      const bool ready=out->owner.state()==DeviceState::ready && !identity_rejected;
      if(!ready && out->mode!=Mode::automatic)
        throw std::runtime_error("GPU live "+observation.stage+": "+observation.error);
      out->canvas=std::make_unique<HistoryCanvas>(out->owner,out->identity,[](const char *why){error("GPU live: %s",why);});
      if(!ready) {
        // The SDL viewport already owns its window. No GPU claim has occurred,
        // so qualified auto can retain that identity and start on CPU.
        if(!identity_rejected)out->owner.retire();
        out->cpu_device=true;
        transition(*out,identity_rejected?"qualification-device-changed":("device-start-"+observation.stage).c_str());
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
    case freej_engine::LiveViewportOp::picture_graph: {
      auto &graph=*static_cast<freej_engine::PictureGraph*>(arg);
      CanvasInput picture_input;picture_input.width=screen.geo.w;picture_input.height=screen.geo.h;picture_input.clear=true;
      if(!automatic_allowed(out,auto_workload(picture_input,outputs.size(),true))) {
        freej_engine::picture_graph_cpu(graph,"qualification-features");
        if(graph.render){graph.output->queue({graph.owner,graph.result,graph.publication,screen.geo.w,screen.geo.h,false});
          try{refresh_picture(out,screen);}catch(...){graph.output->discard(graph.publication);throw;}graph.presented=true;}
        break;
      }
      if(out.cpu_device || out.owner.state()!=DeviceState::ready) {
        freej_engine::picture_graph_cpu(graph,"cpu-output");
        if(graph.render){graph.output->queue({graph.owner,graph.result,graph.publication,screen.geo.w,screen.geo.h,false});try{refresh_picture(out,screen);}catch(...){graph.output->discard(graph.publication);throw;}graph.presented=true;}break;
      }
      if(!out.graph_identity) {
        if(next_output==UINT64_MAX)throw std::runtime_error("GPU graph identity exhausted");
        out.graph_identity=++next_output;
      }
      bool available=true;
      if(graph.render)picture_operation(out.owner,out.owner.generation(),[&](auto*){available=out.owner.resources(out.owner.generation()).available(out.identity);});
      if(!available){freej_engine::picture_graph_cpu(graph,"output-busy");graph.output->queue({graph.owner,graph.result,graph.publication,screen.geo.w,screen.geo.h,false});graph.deferred=true;break;}
      FrameToken reserved,token;
      bool fail_after_plugin=false,fail_admission=false,fail_trace=false,fail_commit=false;
#ifdef FREEJ_GPU_TESTING
      fail_after_plugin=out.fault==LiveFault::graph_submit;
      fail_admission=out.fault==LiveFault::graph_admission;fail_trace=out.fault==LiveFault::graph_trace;fail_commit=out.fault==LiveFault::graph_commit;
      if(fail_after_plugin || fail_admission || fail_trace || fail_commit)out.fault=LiveFault::none;
#endif
      const auto cancel_output=[&]{if(reserved)picture_operation(out.owner,reserved.epoch,[&](auto*){out.owner.resources(reserved.epoch).cancel(reserved);});};
      try {token=execute_picture_graph(out.owner,out.graph_identity,graph,[&]{
        picture_operation(out.owner,out.owner.generation(),[&](auto*){
          reserved=out.owner.resources(out.owner.generation()).begin(out.identity,screen.geo.w,screen.geo.h,
            false,{},false,2,ResourcePool::Target::history).token;
        });return bool(reserved);
      },fail_after_plugin,fail_admission,fail_trace);}catch(...){cancel_output();throw;}
      if(!token) {
        cancel_output();
        if(graph.render && graph.result) {
          graph.output->queue({graph.owner,graph.result,graph.publication,screen.geo.w,screen.geo.h,false});
          try{refresh_picture(out,screen);}catch(...){graph.output->discard(graph.publication);throw;}graph.presented=true;
        }
      }
      if(token) {
#ifdef FREEJ_GPU_TESTING
        if(fail_commit)picture_operation(out.owner,token.epoch,[&](auto*){out.owner.resources(token.epoch).abort_submissions_for_test(1);});
#endif
        bool committed=false;
        try {committed=out.canvas->commit_picture(token,reserved,screen.geo.w,screen.geo.h,
          std::chrono::nanoseconds(std::int64_t(graph.seconds*1e9)));}
        catch(...){cancel_output();picture_operation(out.owner,token.epoch,[&](auto*){out.owner.resources(token.epoch).release(token);});throw;}
        picture_operation(out.owner,token.epoch,[&](auto*){out.owner.resources(token.epoch).release(token);});
        if(!committed){cancel_output();throw std::runtime_error("GPU graph output commit failed");}
        if(graph.output->clear_legacy)graph.output->clear_legacy(screen);
        graph.output->commit({graph.owner,{},graph.publication,screen.geo.w,screen.geo.h,true});
        out.graph_serial=graph.publication;out.graph_epoch=out.owner.generation();out.graph_picture=true;
        out.busy=false;out.pending_display.reset();out.frozen.reset();out.recovery_base.reset();out.recovery_blank=true;out.clear=false;out.software=false;out.cpu_pending=false;
        out.cached.reset();out.cached_revision=0;++out.frames;out.committed_frame=out.frames;
        graph.presented=true;
      }
      break;
    }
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
      refresh_picture(out,screen);
      observe_busy(out,screen);
      if(out.software)break;
      if(out.cpu_device){out.software=true;break;}
      blank_if_needed(out,screen);
      auto frame=materialize(out,screen,true);
      auto *surface=static_cast<SdlScreen&>(screen).sdl_screen;
      for(unsigned y=0;y<screen.geo.h;++y)
        std::memcpy(static_cast<unsigned char*>(surface->pixels)+y*surface->pitch,
                    frame->pixels.data()+y*screen.geo.w,std::size_t(screen.geo.w)*4);
      out.last_software=frame;out.software=true;break;
    }
    case freej_engine::LiveViewportOp::snapshot: {
      refresh_picture(out,screen);
      observe_busy(out,screen);
      if(!out.graph_picture && (out.software || out.cpu_device))sync_software(out,screen);else blank_if_needed(out,screen);
      freej_engine::FrameLease frame;
      if(out.software && !out.graph_picture)frame=out.last_software;
      else frame=materialize(out,screen,false);
      if(!frame)throw std::runtime_error("GPU live snapshot recovery produced no frame");
      static_cast<freej_engine::LiveSnapshotV1*>(arg)->frame=std::move(frame);
      break;
    }
    case freej_engine::LiveViewportOp::compose: {
      refresh_picture(out,screen,false);
      if(out.graph_picture)break;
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
      else if(!automatic_allowed(out,auto_workload(in,outputs.size())))cpu_frame(out,screen,in,"qualification-features");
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
          const bool unsupported=!begun && (why=="draw-limit" ||
            std::any_of(in.draws.begin(),in.draws.end(),[&](const auto &draw){
              return !plan_placement(draw,in.width,in.height).supported();}));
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
          } else {
            // Recover from the frozen tick and release this output's GPU
            // claim after a failed automatic operation.
            cpu_frame(out,screen,in,why.c_str(),out.mode==Mode::automatic && !unsupported);
          }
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
      refresh_picture(out,screen);
      if(out.busy)break; // Keep pending clear/resize and the last committed fence intact.
      if(out.cpu_device){if(out.graph_picture)copy_surface(screen,out.cached);else sync_software(out,screen);handled=false;break;}
      if(out.software && !out.graph_picture)sync_software(out,screen);else blank_if_needed(out,screen);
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
      if(op!=freej_engine::LiveViewportOp::detach && op!=freej_engine::LiveViewportOp::check &&
         op!=freej_engine::LiveViewportOp::picture_graph)
        out.fatal=std::string("GPU live operation failed: ")+failure.what();
      throw;
    }
  };
  bool dispatched=false;
  const bool metadata=op==freej_engine::LiveViewportOp::detach || op==freej_engine::LiveViewportOp::check ||
      op==freej_engine::LiveViewportOp::presented_cpu || op==freej_engine::LiveViewportOp::failure;
  try {dispatched=metadata && DeviceOwner::is_native_thread()?(work(),true):DeviceOwner::dispatch(work);}
  catch(...){if(op!=freej_engine::LiveViewportOp::detach && op!=freej_engine::LiveViewportOp::picture_graph)had_error=true;throw;}
  if(!dispatched && op==freej_engine::LiveViewportOp::present)return true;
  if(!dispatched){had_error=true;throw std::runtime_error("GPU live native viewport dispatch unavailable");}
  return handled;
}
}
RecordingSubmit record_live(ViewPort &screen,RecordingSink &sink,RecordingStamp stamp,const std::vector<float> &audio) {
  return sink.submit(stamp,audio,[&]() -> freej_engine::FrameLease {
    if(!DeviceOwner::is_native_thread())throw std::logic_error("native recording snapshot required");
    if(!outputs.contains(&screen))return {};
    const auto format=screen.get_pixel_format();
    const auto packed=format==ViewPort::BGRA32?freej_engine::FrameFormat::bgra32:
                      format==ViewPort::ARGB32?freej_engine::FrameFormat::argb32:freej_engine::FrameFormat::rgba32;
    if(!sink.accepts({screen.geo.w,screen.geo.h,std::size_t(screen.geo.w)*4,packed}))return {};
    // Keep the lock guard in the library that owns SurfaceLock's TLS, also
    // when the GPU executable and libfreej are independently linked objects.
    // This uses the production snapshot path and its shared readback cache.
    freej_engine::FrameAccess::capture(screen,true);
    return freej_engine::FrameAccess::viewport(screen);
  });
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
      if(!decide_auto(requested_qualification).eligible)
        throw std::logic_error("GPU live automatic selection is not qualified");
  }
  requested_mode=mode;
  static const freej_engine::LiveViewportHooksV1 hooks{call};
  freej_engine::register_live_viewport_v1(&hooks);
}
void enable_qualified_live(const Observation& observation) {
  if(!decide_auto(observation).eligible)throw std::logic_error("GPU live automatic selection is not qualified");
  requested_qualification=observation;enable_live(Mode::automatic);
}
#ifdef FREEJ_GPU_TESTING
ResourceStats live_resources_for_test(ViewPort &screen,bool drain) {
  ResourceStats result;
  DeviceOwner::dispatch([&]{auto &out=*outputs.at(&screen);
    out.owner.operate(out.owner.generation(),[&](auto*){
      auto &pool=out.owner.resources(out.owner.generation());
      if(drain && !pool.drain())throw std::runtime_error("graph validation drain failed");
      pool.poll();
    });
    result=out.owner.resource_stats();
  });return result;
}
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
    result=it->second->cpu_device?it->second->cached:it->second->canvas->capture(true,true);});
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
    if(!out.cpu_device)out.owner.operate(out.owner.generation(),[&](auto*){
      const auto& uploads=out.owner.resources(out.owner.generation()).uploads();
      stats.upload_record_ns=uploads.upload_record.ns;
      stats.upload_calls=uploads.upload_record.calls;
      stats.upload_cache_hits=uploads.cache_hits;
    });
  }});
  return stats;
}
}
