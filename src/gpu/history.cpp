#include "picture_operation.h"
#include "history.h"
#if defined(FREEJ_WINDOWS_SHOW_HOST) && FREEJ_NATIVE_GPU_EFFECTS
#include "picture_render.h"
#endif
#include <algorithm>
#include <stdexcept>

namespace freej_gpu {
namespace {
using Clock=std::chrono::steady_clock;
void native_history() {
  if(!DeviceOwner::is_native_thread())throw std::logic_error("native history owner required");
}
std::uint64_t elapsed(Clock::time_point start) {
  return std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now()-start).count();
}
}
struct HistoryCanvas::Pending {
  CanvasInput input;
  std::vector<Placement> plans;
  std::vector<FrozenDraw> sources;
  FrameToken token,previous;
  std::uint64_t epoch=0;
  int seed=-1,picture_index=-1;
  bool picture=false,blank=false,reset=false;
  bool reported_picture=false;
};
HistoryCanvas::HistoryCanvas(DeviceOwner &owner,std::uint64_t output,Warn warning)
    :owner_(owner),output_(output),warning_(std::move(warning)) {
  if(!DeviceOwner::is_native_thread() || !output || !warning_)throw std::logic_error("native history owner and warning sink required");
}
HistoryCanvas::~HistoryCanvas() { close(); }
bool HistoryCanvas::valid(const freej_engine::FrameLease &frame) const {
  if(!frame)return false;
  const auto &l=frame->layout;
  return l.width && l.height && l.width<=8192 && l.height<=8192 &&
    std::uint64_t(l.width)*l.height*4<=64*1024*1024 &&
    l.stride_bytes==std::size_t(l.width)*4 && frame->pixels.size()==std::size_t(l.width)*l.height &&
    l.format==freej_engine::FrameFormat::rgba32 && frame->source_incarnation && frame->generation;
}
FrozenDraw HistoryCanvas::image(const freej_engine::FrameLease &frame,std::uint64_t epoch) const {
  FrozenDraw draw;draw.frame=frame;
  draw.image={frame->source_incarnation,epoch,frame->generation,frame->layout};return draw;
}
bool HistoryCanvas::blank_for(const CanvasInput &input,bool picture) const {
  return input.clear || !revision_ || input.width!=width_ || input.height!=height_ ||
    (picture_ && !picture) || reset_;
}
bool HistoryCanvas::begin(const CanvasInput &input) {
  if(!DeviceOwner::is_native_thread())throw std::logic_error("native history planning required");
  if(closed_){reason_="canvas-closed";return false;}
  if(pending_){reason_="pending-frame";return false;}
  if(!input.width || !input.height || input.width>8192 || input.height>8192) {
    reason_="canvas-extent";return false;
  }
  if(input.draws.size()>256){reason_="draw-limit";return false;}
  if(owner_.state()!=DeviceState::ready){reason_="owner-unavailable";return false;}
  // Loss notification may arrive after owner retry. Even clear/resize must not
  // reserve in the replacement epoch while old committed metadata is live.
  if(committed_ && committed_.epoch!=owner_.generation()){reason_="stale-history";return false;}
  auto p=std::make_unique<Pending>();p->input=input;p->epoch=owner_.generation();
  p->picture=input.picture && input.picture->layout.width==input.width && input.picture->layout.height==input.height;
  p->reported_picture=input.presentation_seed?picture_:p->picture;
  if(input.presentation_seed && (input.clear || input.picture || !input.draws.empty() ||
      !valid(cpu_) || cpu_revision_!=revision_)){reason_="invalid-presentation-seed";return false;}
  if(p->picture && !valid(input.picture)){reason_="picture-frame";return false;}
  p->blank=input.presentation_seed?false:blank_for(input,p->picture);p->reset=reset_;
  for(const auto &draw:input.draws) {
    auto plan=plan_placement(draw,input.width,input.height,input.linear_placement);
    if(!plan.supported()){reason_=plan.reason;return false;}
    p->plans.push_back(plan);
  }
  p->sources=input.draws;
  if(!p->blank) {
    if(committed_) {
      if(committed_.epoch!=p->epoch){reason_="stale-history";return false;}
      p->previous=committed_;
    } else if(valid(cpu_) && cpu_revision_==revision_) {
      p->seed=p->sources.size();p->sources.push_back(image(cpu_,p->epoch));
    } else {reason_="history-unavailable";return false;}
  }
  if(p->picture){p->picture_index=p->sources.size();p->sources.push_back(image(input.picture,p->epoch));}
  if(p->sources.size()>256){reason_="draw-limit";return false;}
  const bool ran=owner_.operate(p->epoch,[&](auto*) {
    auto &pool=owner_.resources(p->epoch);const auto before=pool.uploads();
    const bool scratch=std::any_of(p->plans.begin(),p->plans.end(),[](const auto &plan){return plan.reads_destination();});
    const auto admission=pool.begin(output_,input.width,input.height,false,p->sources,scratch,2,ResourcePool::Target::history);
    p->token=admission.token;reason_=admission.reason;costs_.upload_bytes+=pool.uploads().upload_bytes-before.upload_bytes;
    costs_.upload_calls+=pool.uploads().upload_record.calls-before.upload_record.calls;
    costs_.upload_cache_hits+=pool.uploads().cache_hits-before.cache_hits;
  });
  if(!ran || !p->token){if(!ran)reason_="owner-unavailable";return false;}
  pool_epoch_=p->epoch;
  pending_=std::move(p);
#if defined(FREEJ_WINDOWS_SHOW_HOST) && FREEJ_NATIVE_GPU_EFFECTS
  // The standalone show owns output 1. Its effect outputs share the same
  // byte budget and borrow the already pinned source upload.
  unsigned output=1;
  for (unsigned i=0;i<input.draws.size();++i) {
    const auto &draw=input.draws[i];
    if (draw.effects.empty()) continue;
    FrameToken previous{};
    for (const auto &effect : draw.effects) {
      SpatialInput spatial;
      spatial.frame=draw.frame;
      if (effect.operation==freej_ops::Operation::glow) spatial.glow=effect.glow;
      else spatial.filter=effect.operation;
      const auto plan=plan_spatial(spatial);
      FrameAdmission stage{{},plan.reason};
      if (plan) owner_.operate(pool_epoch_,[&](auto*) {
        stage=owner_.resources(pool_epoch_).begin(++output,plan.width,plan.height,false,{},plan.needs_scratch());
      });
      GraphTextureInput source{previous,{},0};
      if (!previous) source.cpu=draw;
      const bool submitted=stage.token && encode_picture_spatial(owner_,stage.token,plan,{source});
      owner_.operate(pool_epoch_,[&](auto*) {
        auto &pool=owner_.resources(pool_epoch_);
        if (previous) pool.release(previous);
        if (!submitted && stage.token) pool.cancel(stage.token);
      });
      if (!submitted) {
        abort();
        reason_=stage.token?"effect-submit":stage.reason;
        return false;
      }
      previous=stage.token;
    }
    bool bound=false;
    owner_.operate(pool_epoch_,[&](auto*) {
      auto &pool=owner_.resources(pool_epoch_);
      bound=pool.bind_effect(pending_->token,i,previous);
      pool.release(previous);
    });
    if (!bound) { abort();reason_="effect-bind";return false; }
  }
#endif
  reason_="none";return true;
}
bool HistoryCanvas::submit() {
  native_history();
  if(!pending_){reason_="no-pending-frame";return false;}
  auto &p=*pending_;const auto epoch=p.epoch;bool submitted=false;
  const auto start=Clock::now();bool ran=false;
  try {
    ran=owner_.operate(epoch,[&](auto *device) {
      PlacementRenderer renderer(device);auto &pool=owner_.resources(epoch);
      std::uint64_t copies=0;
      submitted=pool.submit_history(p.token,p.previous,[&](auto *command,auto *target,auto *scratch,auto *previous,const auto &sources) {
        std::vector<SDL_GPUTexture*> draws(sources.begin(),sources.begin()+p.plans.size());
        auto *initial=p.seed>=0?sources[p.seed]:previous;
        copies=renderer.composite(command,target,scratch,p.input.width,p.input.height,p.plans,draws,
                                  {0,0,0,p.input.opaque_clear?1.f:0.f},initial);
        if(p.picture) {
          auto *copy=SDL_BeginGPUCopyPass(command);if(!copy)throw std::runtime_error(SDL_GetError());
          const SDL_GPUTextureLocation from{sources[p.picture_index],0,0,0,0,0},to{target,0,0,0,0,0};
          SDL_CopyGPUTextureToTexture(copy,&from,&to,p.input.width,p.input.height,1,false);SDL_EndGPUCopyPass(copy);
          ++copies;
        }
      });
      if(!submitted){pool.cancel(p.token);return;}
      if(committed_)pool.release(committed_);
      committed_=p.token;epoch_=epoch;++revision_;width_=p.input.width;height_=p.input.height;
      timestamp_=p.input.timestamp;picture_=p.reported_picture;
      if(p.input.presentation_seed)cpu_revision_=revision_;
      else {cpu_.reset();cpu_revision_=0;}
      gpu_observation_.reset();
      snapshots_.clear();
      if(p.reset){reset_=false;++costs_.resets;}
      const auto draws=std::count_if(p.plans.begin(),p.plans.end(),[](const auto &plan){return !plan.empty();});
      costs_.gpu_draws+=draws;
      costs_.canvas_copy_bytes+=std::uint64_t(width_)*height_*4*copies;
      ++costs_.gpu_commits;
    });
  } catch(...) {
    costs_.submit_record_ns+=elapsed(start);lost(epoch);throw;
  }
  costs_.submit_record_ns+=elapsed(start);
  if(!ran && owner_.state()==DeviceState::ready && owner_.generation()==epoch) {
    reason_="owner-dispatch";return false; // Keep the reservation for retry/cancel.
  }
  if(!submitted) {
    ++costs_.aborts;reason_="submission-aborted";
    if(owner_.state()!=DeviceState::ready)lost(epoch);
  } else reason_="none";
  pending_.reset();
  return submitted;
}
bool HistoryCanvas::abort() {
  native_history();
  if(!pending_)return false;
  const auto token=pending_->token;
  if(owner_.state()==DeviceState::ready && owner_.generation()==token.epoch) {
    bool cancelled=false;
    if(!owner_.operate(token.epoch,[&](auto*){cancelled=owner_.resources(token.epoch).cancel(token);}) || !cancelled) {
      reason_="owner-dispatch";return false;
    }
  }
  pending_.reset();++costs_.aborts;reason_="frame-aborted";return true;
}
bool HistoryCanvas::commit_picture(FrameToken source,FrameToken reserved,unsigned width,unsigned height,std::chrono::nanoseconds timestamp) {
  GraphTextureInput input;input.resident=source;
  return commit_picture(std::move(input),reserved,width,height,timestamp);
}
bool HistoryCanvas::commit_picture(GraphTextureInput source,FrameToken reserved,unsigned width,unsigned height,std::chrono::nanoseconds timestamp) {
  native_history();
  if(pending_ || closed_ || !reserved || reserved.epoch!=owner_.generation() || reserved.output!=output_)return false;
  bool submitted=false;
  picture_operation(owner_,reserved.epoch,[&](auto*){
    auto &pool=owner_.resources(reserved.epoch);
    submitted=pool.submit_graph(reserved,{source},[&](auto *command,auto *target,auto*,const auto &textures){
      auto *copy=SDL_BeginGPUCopyPass(command);if(!copy)throw std::runtime_error(SDL_GetError());
      const SDL_GPUTextureLocation from{textures[0],0,0,0,0,0},to{target,0,0,0,0,0};
      SDL_CopyGPUTextureToTexture(copy,&from,&to,width,height,1,false);SDL_EndGPUCopyPass(copy);
    });
    if(!submitted){pool.cancel(reserved);return;}
    if(committed_)pool.release(committed_);
    committed_=reserved;epoch_=pool_epoch_=reserved.epoch;width_=width;height_=height;timestamp_=timestamp;
    picture_=true;cpu_.reset();cpu_revision_=0;gpu_observation_.reset();snapshots_.clear();++revision_;++costs_.gpu_commits;
    costs_.canvas_copy_bytes+=std::uint64_t(width)*height*4;reason_="none";
  });return submitted;
}
bool HistoryCanvas::lost(std::uint64_t epoch) {
  if(!DeviceOwner::is_native_thread())throw std::logic_error("native history loss required");
  if(closed_ || !epoch || epoch==lost_epoch_ || (epoch_!=epoch && (!pending_ || pending_->epoch!=epoch)) ||
     (owner_.state()==DeviceState::ready && owner_.generation()==epoch))return false;
  lost_epoch_=epoch;committed_={};epoch_=0;pending_.reset();
  gpu_observation_.reset();
  if(!valid(cpu_) || cpu_revision_!=revision_) {
    cpu_.reset();snapshots_.clear();
    if(!reset_) {
      reset_=true;++costs_.warnings;
      warning_("GPU history lost; clearing the logical canvas once on the next committed frame");
    }
  }
  reason_=reset_?"history-lost-reset":"history-restored-snapshot";return true;
}
freej_engine::FrameLease HistoryCanvas::cpu_frame(const std::vector<std::uint32_t> &pixels,unsigned width,unsigned height,std::chrono::nanoseconds timestamp) {
  auto frame=snapshots_.prepare(pixels.data(),{width,height,std::size_t(width)*4,freej_engine::FrameFormat::rgba32});
  if(!frame)return {};
  snapshots_.publish(frame);auto lease=snapshots_.acquire();snapshots_.clear();
  // The store is private to this native object. Stamp before any immutable
  // lease escapes; FrameStore's generic publication otherwise supplies now.
  frame->timestamp=timestamp;return lease;
}
freej_engine::FrameLease HistoryCanvas::retained_cpu() const {
  native_history();return valid(cpu_)&&cpu_revision_==revision_?cpu_:freej_engine::FrameLease{};
}
freej_engine::FrameLease HistoryCanvas::capture(bool retain,bool force_gpu) {
  native_history();
  if(!force_gpu && valid(cpu_) && cpu_revision_==revision_)return cpu_;
  if(!committed_ || owner_.generation()!=committed_.epoch || owner_.state()!=DeviceState::ready)return {};
  auto frame=gpu_observation_;
  if(!frame) {
    if(std::uint64_t(width_)*height_*4>64*1024*1024)return {};
    std::vector<unsigned char> bytes;bool read=false;const auto start=Clock::now();
    owner_.operate(committed_.epoch,[&](auto*) {
      auto &pool=owner_.resources(committed_.epoch);const auto before=pool.stats().download_bytes;
      read=pool.materialize(committed_,bytes);costs_.download_bytes+=pool.stats().download_bytes-before;
    });
    costs_.download_ns+=elapsed(start);
    if(!read)return {};
    std::vector<std::uint32_t> words(bytes.size()/4);
    for(std::size_t i=0;i<words.size();++i)
      words[i]=(std::uint32_t(bytes[4*i+3])<<24)|(std::uint32_t(bytes[4*i])<<16)|(std::uint32_t(bytes[4*i+1])<<8)|bytes[4*i+2];
    frame=cpu_frame(words,width_,height_,timestamp_);
  }
  if(retain && frame) {
    gpu_observation_=frame;
    if(!force_gpu){cpu_=frame;cpu_revision_=revision_;}
  }
  return frame;
}
freej_engine::FrameLease HistoryCanvas::cpu_base(const CanvasInput &input) {
  native_history();
  if(closed_ || !input.width || !input.height || input.width>8192 || input.height>8192 ||
     std::uint64_t(input.width)*input.height*4>64*1024*1024)return {};
  const bool picture=input.picture && input.picture->layout.width==input.width && input.picture->layout.height==input.height;
  if(blank_for(input,picture))return cpu_frame(std::vector<std::uint32_t>(std::size_t(input.width)*input.height),input.width,input.height,input.timestamp);
  return capture(true);
}
bool HistoryCanvas::commit_cpu(freej_engine::FrameLease frame,bool picture) {
  native_history();
  if(closed_ || pending_ || !valid(frame))return false;
  if(committed_ && owner_.generation()==committed_.epoch && owner_.state()==DeviceState::ready) {
    bool released=false;
    if(!owner_.operate(committed_.epoch,[&](auto*){released=owner_.resources(committed_.epoch).release(committed_);}) || !released)
      return false;
  }
  committed_={};epoch_=0;width_=frame->layout.width;height_=frame->layout.height;timestamp_=frame->timestamp;
  ++revision_;cpu_=std::move(frame);cpu_revision_=revision_;gpu_observation_.reset();picture_=picture;snapshots_.clear();
  if(reset_){reset_=false;++costs_.resets;}
  ++costs_.cpu_commits;reason_="none";return true;
}
void HistoryCanvas::close() {
  if(!DeviceOwner::is_native_thread())std::terminate();
  if(closed_)return;
  if(pending_ && !abort())return;
  if(pool_epoch_ && owner_.generation()==pool_epoch_ && owner_.state()==DeviceState::ready) {
    if(!owner_.operate(pool_epoch_,[&](auto*) {auto &pool=owner_.resources(pool_epoch_);if(committed_)pool.release(committed_);pool.detach(output_);})) {
      reason_="owner-dispatch";return;
    }
  }
  closed_=true;pool_epoch_=epoch_=0;committed_={};cpu_.reset();gpu_observation_.reset();snapshots_.clear();
}
}
