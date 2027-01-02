#include "resources.h"
#include "device_owner.h"
#include "rgb_to_nv12.h"
#include "shader_registry.h"
#include "../engine/frame_diagnostics.h"
#include "../include/layout_fit.h"
#include <algorithm>
#include <cstring>
#include <limits>
#include <stdexcept>
#include <string_view>

namespace freej_gpu {
namespace {
template<class F> struct OnExit { F fn; bool active=true; ~OnExit(){if(active)fn();} };
}
struct ResourcePool::Slot {
  enum State { idle,recording,submitted } state=idle;
  std::uint64_t serial=0;
  unsigned width=0,height=0;
  SDL_GPUTexture *target=nullptr,*scratch=nullptr;
  SDL_GPUTransferBuffer *download=nullptr;
  SDL_GPUBuffer *plane_storage=nullptr;
  std::optional<Nv12Layout> nv12;
  std::uint64_t download_bytes() const { return nv12 ? nv12->bytes() : std::uint64_t(width)*height*4; }
  SDL_GPUCommandBuffer *command=nullptr;
  SDL_GPUFence *fence=nullptr;
  bool completed=false,released=false,cancel_requested=false;
  bool download_queued=false,history=false;
  unsigned pins=0;
  std::vector<FrameToken> parents;
  std::vector<UploadResult> sources;
  std::shared_ptr<const void> admission;
#ifdef FREEJ_GPU_TESTING
  bool held=false;
#endif
};
struct ResourcePool::Output {
  std::vector<Slot> slots;
  bool detached=false, single_slot=false;
  explicit Output(unsigned count=2):slots(count){}
};
struct ResourcePool::Presentation {
  SDL_GPUDevice *device;
  SDL_GPUTextureFormat format;
  SDL_GPUShader *vertex=nullptr,*fragment=nullptr;
  SDL_GPUGraphicsPipeline *pipeline=nullptr;
  SDL_GPUGraphicsPipeline *overlay=nullptr,*contained=nullptr;
  SDL_GPUSampler *sampler=nullptr;
  Presentation(SDL_GPUDevice *d,SDL_GPUTextureFormat f):device(d),format(f) {
    const auto assets=freej::gpu::shader_assets();
    vertex=SDL_CreateGPUShader(device,&assets[4].info);
    fragment=SDL_CreateGPUShader(device,&assets[5].info);
    if(vertex && fragment) {
      SDL_GPUColorTargetDescription color{format,{}};
      SDL_GPUGraphicsPipelineCreateInfo info{};
      info.vertex_shader=vertex;info.fragment_shader=fragment;
      info.primitive_type=SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
      info.target_info={&color,1,SDL_GPU_TEXTUREFORMAT_INVALID,false};
      pipeline=SDL_CreateGPUGraphicsPipeline(device,&info);
      SDL_GPUSamplerCreateInfo sample{};
      sample.address_mode_u=sample.address_mode_v=sample.address_mode_w=SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
      sampler=SDL_CreateGPUSampler(device,&sample);
    }
  }
  bool prepare_texture(SDL_GPUGraphicsPipeline *&target,bool blend) {
      if(target)return true;
      const auto assets=freej::gpu::shader_assets();
      SDL_GPUColorTargetDescription color{format,{}};
      SDL_GPUGraphicsPipelineCreateInfo info{};
      info.vertex_shader=vertex;info.primitive_type=SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
      info.target_info={&color,1,SDL_GPU_TEXTUREFORMAT_INVALID,false};
      auto *ui=SDL_CreateGPUShader(device,&assets[1].info);
      if(ui) {
        info.fragment_shader=ui;
        color.blend_state.enable_blend=blend;
        color.blend_state.src_color_blendfactor=SDL_GPU_BLENDFACTOR_SRC_ALPHA;
        color.blend_state.dst_color_blendfactor=SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        color.blend_state.color_blend_op=SDL_GPU_BLENDOP_ADD;
        color.blend_state.src_alpha_blendfactor=SDL_GPU_BLENDFACTOR_ONE;
        color.blend_state.dst_alpha_blendfactor=SDL_GPU_BLENDFACTOR_ONE_MINUS_SRC_ALPHA;
        color.blend_state.alpha_blend_op=SDL_GPU_BLENDOP_ADD;
        target=SDL_CreateGPUGraphicsPipeline(device,&info);
        SDL_ReleaseGPUShader(device,ui);
      }
      return target;
  }
  ~Presentation() {
    if(contained)SDL_ReleaseGPUGraphicsPipeline(device,contained);
    if(overlay)SDL_ReleaseGPUGraphicsPipeline(device,overlay);
    if(sampler)SDL_ReleaseGPUSampler(device,sampler);
    if(pipeline)SDL_ReleaseGPUGraphicsPipeline(device,pipeline);
    if(fragment)SDL_ReleaseGPUShader(device,fragment);
    if(vertex)SDL_ReleaseGPUShader(device,vertex);
  }
  bool valid()const{return pipeline && sampler;}
};
ResourcePool::ResourcePool(SDL_GPUDevice *device,std::uint64_t epoch,ResourceStats &stats,std::function<void()> lost,std::function<bool()> alive)
    :device_(device),epoch_(epoch),stats_(stats),lost_callback_(std::move(lost)),alive_(std::move(alive)),uploads_(device,epoch,upload_counters_,&stats) {}
ResourcePool::~ResourcePool() {
  if (!DeviceOwner::is_native_thread() || encoding_) std::terminate();
  destroying_=true;
  if (!lost_) drain();
  for (auto &[id,output]:outputs_) for (auto &slot:output->slots) {
    slot.sources.clear();
    reset(slot);
  }
}
const UploadCounters &ResourcePool::uploads() const {
  if (!DeviceOwner::is_native_thread()) throw std::logic_error("native resource observation required");
  return upload_counters_;
}
const ResourceStats &ResourcePool::stats() const {
  if (!DeviceOwner::is_native_thread()) throw std::logic_error("native resource observation required");
  return stats_;
}
void ResourcePool::reset(Slot &slot) {
  unpin_parent(slot);
  if (slot.command) { SDL_CancelGPUCommandBuffer(slot.command); slot.command=nullptr; ++stats_.cancelled; }
  if (slot.fence) { SDL_ReleaseGPUFence(device_,slot.fence);slot.fence=nullptr;++stats_.fence_releases; }
  const auto bytes=std::uint64_t(slot.width)*slot.height*4;
  if (slot.download) { SDL_ReleaseGPUTransferBuffer(device_,slot.download);slot.download=nullptr;released(stats_,slot.download_bytes()); }
  if (slot.plane_storage) { SDL_ReleaseGPUBuffer(device_,slot.plane_storage);slot.plane_storage=nullptr;released(stats_,slot.download_bytes()); }
  if (slot.target) { SDL_ReleaseGPUTexture(device_,slot.target);slot.target=nullptr;released(stats_,bytes); }
  if (slot.scratch) { SDL_ReleaseGPUTexture(device_,slot.scratch);slot.scratch=nullptr;released(stats_,bytes); }
  if (slot.state!=Slot::idle) --stats_.inflight;
  slot=Slot{};
}
ResourcePool::Slot *ResourcePool::find(FrameToken token) {
  if (!DeviceOwner::is_native_thread() || lost_ || !alive_() || token.epoch!=epoch_ || !token.serial) return nullptr;
  return locate(token);
}
ResourcePool::Slot *ResourcePool::locate(FrameToken token) {
  if(token.epoch!=epoch_ || !token.serial)return nullptr;
  auto it=outputs_.find(token.output); if (it==outputs_.end()) return nullptr;
  for (auto &slot:it->second->slots) if (slot.serial==token.serial && slot.state!=Slot::idle) return &slot;
  return nullptr;
}
void ResourcePool::unpin_parent(Slot &slot) {
  for(auto token:slot.parents)if(auto *parent=locate(token)) {
    if(!parent->pins)std::terminate();
    --parent->pins;
  }
  slot.parents.clear();
}
void ResourcePool::poll() {
  if (!DeviceOwner::is_native_thread() || lost_ || encoding_ || !alive_()) return;
  uploads_.poll();
  // Complete dependencies before considering any slot for recycling, including
  // parents earlier in slot/map order than their consuming child.
  for(auto &[id,output]:outputs_)for(auto &slot:output->slots) {
    if(slot.fence && !slot.completed) {
      const bool signalled=SDL_QueryGPUFence(device_,slot.fence);++stats_.completion_queries;
#ifdef FREEJ_GPU_TESTING
      const bool held=hold_ || slot.held || held_outputs_.contains(id);
      if(signalled && held)++stats_.held_signals;
      if(signalled && !held)slot.completed=true;
#else
      if(signalled)slot.completed=true;
#endif
    }
    if(slot.completed)unpin_parent(slot);
  }
  for (auto it=outputs_.begin();it!=outputs_.end();) {
    bool busy=false;
    for (auto &slot:it->second->slots) {
      if (slot.state==Slot::submitted && slot.completed && slot.released && !slot.pins) {
        SDL_ReleaseGPUFence(device_,slot.fence);slot.fence=nullptr;++stats_.fence_releases;
        slot.sources.clear();slot.admission.reset();slot.state=Slot::idle;slot.serial=0;--stats_.inflight;
      }
      if (slot.state!=Slot::idle) busy=true;
    }
    if (it->second->detached && !busy) {
      for (auto &slot:it->second->slots) reset(slot);
      it=outputs_.erase(it);
    } else ++it;
  }
}
bool ResourcePool::allowed_allocation() {
#ifdef FREEJ_GPU_TESTING
  if (fail_after_==0) return false;
  if (fail_after_>0) --fail_after_;
#endif
  return true;
}
bool ResourcePool::available(std::uint64_t output) {
  if(!DeviceOwner::is_native_thread() || lost_ || encoding_ || !alive_())return false;
  poll();auto it=outputs_.find(output);
  if(it==outputs_.end())return true;
  if(it->second->detached)return false;
  for(const auto &slot:it->second->slots)if(slot.state==Slot::idle)return true;
  return false;
}
std::uint64_t ResourcePool::history_reserve(std::uint64_t output,std::uint64_t pending,const Slot *reading) const {
  // A lone canvas can reclaim its own completed sources and previous target.
  // With siblings, allow even a busy output to keep every pin. Each history
  // target needs room for a download unless it already owns one or can trade
  // its private scratch. Count reservations only, never allocate on display.
  bool shared=false;
  for(const auto &[id,entry]:outputs_)for(const auto &slot:entry->slots) {
    if(!slot.target)continue;
    if(id!=output)shared=true;
    if(&slot!=reading && slot.history && slot.state!=Slot::idle && !slot.released && !slot.scratch && !slot.download)
      pending+=std::uint64_t(slot.width)*slot.height*4;
  }
  return shared?pending:0;
}
FrameAdmission ResourcePool::begin(std::uint64_t output,unsigned width,unsigned height,bool download,const std::vector<FrozenDraw> &sources,bool scratch,unsigned slots,Target kind,bool prefer_nv12) {
  if (!DeviceOwner::is_native_thread() || lost_ || !alive_()) return {{},"owner-unavailable"};
  if (encoding_) return {{},"encode-reentry"};
  if(slots<(kind==Target::editor ? 1u : 2u) || slots>512)return {{},"slot-limit"};
#ifdef FREEJ_GPU_TESTING
  if(pressure_){--pressure_;return {{},pressure_budget_?"byte-budget":"queue-full"};}
#endif
  if (sources.size()>256) return {{},"draw-limit"};
  std::uint64_t bytes=0;
  if (!output || !rgba_resource_bytes(width,height,bytes)) return {{},"invalid-target"};
  if (serial_==std::numeric_limits<std::uint64_t>::max()) return {{},"serial-exhausted"};
  poll();
  auto it=outputs_.find(output);
  if (it!=outputs_.end() && it->second->detached) return {{},"output-detached"};
  const bool new_output=it==outputs_.end();
  if (new_output) {
    if (outputs_.size()>=16) return {{},"output-limit"};
    it=outputs_.emplace(output,std::make_unique<Output>(slots)).first;
  }
  OnExit rollback{[&] { if (new_output) {
    for (auto &candidate:it->second->slots) reset(candidate);
    outputs_.erase(it);
  } }};
  auto &entry=*it->second;
  const bool editor=kind==Target::editor;
  if (editor && entry.single_slot && std::any_of(entry.slots.begin(),entry.slots.end(),
      [](const auto &candidate){return candidate.state!=Slot::idle;}))
    return {{},"byte-budget-pending"};
  auto nv12=editor && download && prefer_nv12 ? nv12_layout(width,height) : std::nullopt;
  if (nv12) {
    if (!nv12_) nv12_=std::make_unique<Nv12Converter>(device_);
    if (!*nv12_) nv12.reset();
  }
  const auto transfer_bytes=nv12 ? nv12->bytes() : bytes;
  Slot *slot=nullptr;
  for (auto &candidate:entry.slots) if (candidate.state==Slot::idle) {
    if (!slot) slot=&candidate;
    if (editor && candidate.target && candidate.width==width && candidate.height==height &&
        (download || !candidate.download) && bool(candidate.nv12)==bool(nv12)) {slot=&candidate;break;}
    if (!editor) break;
  }
  if (!slot) return {{},"queue-full"};
  if (slot->width!=width || slot->height!=height || (!download && slot->download) || bool(slot->nv12)!=bool(nv12))
    reset(*slot);
  std::vector<UploadResult> images;
  images.reserve(sources.size());
  const auto encoding=[editor](const FrozenDraw &draw) {
    return editor && draw.image.layout.format==freej_engine::FrameFormat::bgra32 ?
        PixelEncoding::bgra_bytes : PixelEncoding::native_argb_word;
  };
  for (const auto &draw:sources) {
    auto image=uploads_.lookup(draw,encoding(draw));
    if (!image && std::string(image.reason)!="cache-miss") return {{},image.reason};
    images.push_back(std::move(image));
  }
  auto estimate=uploads_.estimate(sources);
  if (std::string(estimate.reason)=="source-limit") { uploads_.evict_idle(sources);estimate=uploads_.estimate(sources); }
  if (std::string(estimate.reason)!="none") return {{},estimate.reason};
  const bool history=kind==Target::history;
  if(history && bytes>stats_.limit/2)return {{},"byte-budget"};
  const auto reserve=history_reserve(output,history && !download && !scratch && !slot->scratch?bytes:0);
  auto output_bytes=reserve;
  if (!add_frame_bytes(output_bytes,bytes,!slot->target,scratch && !slot->scratch,false) ||
      !add_resource_bytes(output_bytes,transfer_bytes,unsigned(download && !slot->download)+unsigned(nv12 && !slot->plane_storage)))
    return {{},"size-overflow"};
  auto required=output_bytes;
  if (!add_resource_bytes(required,estimate.bytes)) return {{},"size-overflow"};
  if (editor && !fits(stats_,required)) {
    // Drop idle canvases before evicting source storage that this frame may
    // reuse. Busy slots still own their targets, source leases and fences.
    for (auto &[id,other]:outputs_) for (auto &candidate:other->slots) {
      if (&candidate!=slot && candidate.state==Slot::idle && candidate.target && !fits(stats_,required))
        reset(candidate);
    }
  }
  if (!fits(stats_,required)) {
    uploads_.evict_idle(sources);
    estimate=uploads_.estimate(sources);
    if (std::string_view(estimate.reason)!="none") return {{},estimate.reason};
    required=output_bytes;
    if (!add_resource_bytes(required,estimate.bytes)) return {{},"size-overflow"};
    if (!fits(stats_,required)) {
      if (editor && std::any_of(entry.slots.begin(),entry.slots.end(),[](const auto &candidate) {
            return candidate.state==Slot::submitted && candidate.released && !candidate.completed;
          })) {
        entry.single_slot=true;
        return {{},"byte-budget-pending"};
      }
      return {{},"byte-budget"};
    }
  }
  // Admission above includes every source upload/texture and target/download.
  // Cached hits are pinned before misses can recycle any idle source entry.
  slot->width=width;slot->height=height;slot->nv12=nv12;
  for (std::size_t n=0;n<sources.size();++n) if (!images[n]) {
    const auto &source=sources[n];
    images[n]=uploads_.get(source,encoding(source),source.retain_upload ?
        UploadCache::Retention::frozen : UploadCache::Retention::streaming);
    if (!images[n]) {
      if (std::string(images[n].reason)=="submit") { abandon();lost_callback_(); }
      return {{},images[n].reason};
    }
  }
  if (!slot->target) {
    SDL_GPUTextureCreateInfo info{}; info.type=SDL_GPU_TEXTURETYPE_2D;info.format=SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    info.usage=SDL_GPU_TEXTUREUSAGE_COLOR_TARGET|SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width=width;info.height=height;info.layer_count_or_depth=1;info.num_levels=1;
    if (allowed_allocation()) slot->target=SDL_CreateGPUTexture(device_,&info);
    if (!slot->target) { reset(*slot);return {{},"target-allocation"}; }
    allocated(stats_,bytes);
  }
  if (download && !slot->download) {
    const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,Uint32(transfer_bytes),0};
    if (allowed_allocation()) slot->download=SDL_CreateGPUTransferBuffer(device_,&info);
    if (!slot->download) { reset(*slot);return {{},"download-allocation"}; }
    allocated(stats_,transfer_bytes);
  }
  if (nv12 && !slot->plane_storage) {
    const SDL_GPUBufferCreateInfo info{SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE,Uint32(transfer_bytes),0};
    if (allowed_allocation()) slot->plane_storage=SDL_CreateGPUBuffer(device_,&info);
    if (!slot->plane_storage) { reset(*slot);return {{},"plane-buffer-allocation"}; }
    allocated(stats_,transfer_bytes);
  }
  if (scratch && !slot->scratch) {
    SDL_GPUTextureCreateInfo info{};info.type=SDL_GPU_TEXTURETYPE_2D;info.format=SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    info.usage=SDL_GPU_TEXTUREUSAGE_COLOR_TARGET|SDL_GPU_TEXTUREUSAGE_SAMPLER;
    info.width=width;info.height=height;info.layer_count_or_depth=1;info.num_levels=1;
    if(allowed_allocation())slot->scratch=SDL_CreateGPUTexture(device_,&info);
    if(!slot->scratch){reset(*slot);return {{},"scratch-allocation"};}
    allocated(stats_,bytes);
  }
  slot->sources=std::move(images);slot->state=Slot::recording;
  slot->released=slot->completed=slot->cancel_requested=false;slot->serial=++serial_;
  slot->download_queued=false;slot->history=history;
#ifdef FREEJ_GPU_TESTING
  slot->held=false;
#endif
  ++stats_.inflight;if (stats_.inflight>stats_.peak_inflight) stats_.peak_inflight=stats_.inflight;
  rollback.active=false;return {{epoch_,output,slot->serial},"none"};
}
bool ResourcePool::cancel(FrameToken token) {
  auto *slot=find(token);if (!slot || slot->state!=Slot::recording) return false;
  if (encoding_ && slot->command) { slot->cancel_requested=true;return true; }
  unpin_parent(*slot);
  slot->sources.clear();slot->admission.reset();slot->serial=0;slot->state=Slot::idle;--stats_.inflight;++stats_.cancelled;
  return true;
}
bool ResourcePool::submit(FrameToken token,const Encode &encode) {
  if (!DeviceOwner::is_native_thread() || encoding_) return false;
  auto *slot=find(token);if (!slot || slot->state!=Slot::recording) return false;
  std::vector<SDL_GPUTexture*> images;
  try { images.reserve(slot->sources.size());for (const auto &image:slot->sources) images.push_back(image.texture); }
  catch (...) { cancel(token);throw; }
  slot->command=SDL_AcquireGPUCommandBuffer(device_);
  if (!slot->command) { cancel(token);return false; }
  encoding_=true;
  try {
#ifdef FREEJ_GPU_TESTING
    if(throw_encode_)throw std::runtime_error("injected GPU encoding exception");
#endif
    encode(slot->command,slot->target,images);
  }
  catch (...) { encoding_=false;reset(*slot);throw; }
  encoding_=false;
  if (lost_ || !alive_() || slot->cancel_requested) { reset(*slot);poll();return false; }
  if (slot->nv12) {
    if (!nv12_->record(slot->command,slot->target,slot->plane_storage,slot->download,*slot->nv12)) {
      reset(*slot);return false;
    }
    slot->download_queued=true;
  } else if (slot->download) {
    auto *copy=SDL_BeginGPUCopyPass(slot->command);
    if (!copy) { reset(*slot);return false; }
    const SDL_GPUTextureRegion region{slot->target,0,0,0,0,0,slot->width,slot->height,1};
    const SDL_GPUTextureTransferInfo destination{slot->download,0,slot->width,slot->height};
    SDL_DownloadFromGPUTexture(copy,&region,&destination);SDL_EndGPUCopyPass(copy);
    slot->download_queued=true;
  }
  auto *command=slot->command;slot->command=nullptr;
#ifdef FREEJ_GPU_TESTING
  if(abort_submits_) {
    --abort_submits_;SDL_CancelGPUCommandBuffer(command);++stats_.cancelled;reset(*slot);return false;
  }
  if (fail_submit_) {
    SDL_CancelGPUCommandBuffer(command);++stats_.cancelled;abandon();lost_callback_();return false;
  }
#endif
  slot->fence=SDL_SubmitGPUCommandBufferAndAcquireFence(command);
  if (!slot->fence) { abandon();lost_callback_();return false; }
  if (slot->download_queued) {
    ++stats_.downloads;
    stats_.download_bytes+=slot->download_bytes();
    stats_.download_logical_bytes+=slot->nv12 ? slot->nv12->logical_bytes() : slot->download_bytes();
    if (slot->nv12) ++stats_.nv12_downloads;
  }
  ++stats_.fences;++stats_.submitted;slot->state=Slot::submitted;return true;
}
bool ResourcePool::submit_composite(FrameToken token,const CompositeEncode &encode) {
  auto *slot=find(token);
  if(!slot || !slot->scratch)return false;
  return submit(token,[&](auto *command,auto *target,const auto &sources) {
    encode(command,target,slot->scratch,sources);
  });
}
bool ResourcePool::bind_effect(FrameToken history,unsigned index,FrameToken effect) {
  if (!DeviceOwner::is_native_thread() || encoding_) return false;
  auto *slot=find(history), *parent=find(effect);
  if (!slot || !slot->history || slot->state!=Slot::recording || index>=slot->sources.size() ||
      !parent || parent->state!=Slot::submitted || parent->released) return false;
  slot->parents.push_back(effect);
  ++parent->pins;
  // The effect submission owns its source until its own fence signals.
  slot->sources[index]={parent->target,"none",{}};
  return true;
}
bool ResourcePool::submit_history(FrameToken token,FrameToken previous,const HistoryEncode &encode) {
  if(!DeviceOwner::is_native_thread() || encoding_)return false;
  auto *slot=find(token);if(!slot || slot->state!=Slot::recording)return false;
  Slot *parent=nullptr;
  if(previous) {
    if(previous.output!=token.output)return false;
    parent=find(previous);
    if(!parent || parent==slot || parent->state!=Slot::submitted || parent->released ||
       parent->width!=slot->width || parent->height!=slot->height)return false;
    slot->parents.push_back(previous);++parent->pins;
  }
  return submit(token,[&](auto *command,auto *target,const auto &sources) {
    encode(command,target,slot->scratch,parent?parent->target:nullptr,sources);
  });
}
bool ResourcePool::submit_graph(FrameToken token,const std::vector<GraphTextureInput> &inputs,const CompositeEncode &encode) {
  if(!DeviceOwner::is_native_thread() || encoding_)return false;
  auto *slot=find(token);if(!slot || slot->state!=Slot::recording || inputs.size()>3)return false;
  std::vector<SDL_GPUTexture*> textures;
  try {
    for(const auto &input:inputs) {
      if(input.resident) {
        auto *parent=find(input.resident);
        if(!parent || parent==slot || parent->state!=Slot::submitted || parent->released ||
           parent->width!=slot->width || parent->height!=slot->height) {cancel(token);return false;}
        slot->parents.push_back(input.resident);++parent->pins;textures.push_back(parent->target);
      } else {
        UploadResult image;
        if(input.prepared) {
          const auto prepared=graph_uploads_.find(token.output);
          if(prepared==graph_uploads_.end() || input.prepared>prepared->second.size()) {cancel(token);return false;}
          image=prepared->second[input.prepared-1];
        }else image=uploads_.get(input.cpu);
        if(!image){
          if(std::string(image.reason)=="submit"){abandon();lost_callback_();}
          else cancel(token);
          return false;
        }
        textures.push_back(image.texture);slot->sources.push_back(std::move(image));
      }
    }
    return submit(token,[&](auto *command,auto *target,const auto&) {encode(command,target,slot->scratch,textures);});
  }catch(...){cancel(token);throw;}
}
FrameToken ResourcePool::renew_graph(FrameToken token) {
  if(encoding_ || serial_==std::numeric_limits<std::uint64_t>::max())return {};
  auto *slot=find(token);
  if(!slot || slot->state!=Slot::submitted || slot->released || slot->history || slot->admission)return {};
#ifdef FREEJ_GPU_TESTING
  if(hold_ || held_outputs_.contains(token.output))return {};
#endif
  poll();
  std::vector<Slot*> pending;
  if(!slot->completed)pending.push_back(slot);
  if(slot->pins)for(auto &[id,output]:outputs_)for(auto &child:output->slots) {
    for(auto parent:child.parents)if(parent.output==token.output && parent.serial==token.serial) {
      if(id!=token.output || child.state!=Slot::submitted)return {};
      pending.push_back(&child);
      break;
    }
  }
  if(!pending.empty()) {
    std::vector<SDL_GPUFence*> fences;
    fences.reserve(pending.size());
    for(auto *child:pending)fences.push_back(child->fence);
#ifdef FREEJ_GPU_TESTING
    const bool failed=fail_wait_;
#else
    constexpr bool failed=false;
#endif
    if(failed || !SDL_WaitForGPUFences(device_,true,fences.data(),Uint32(fences.size()))) {
      abandon();lost_callback_();return {};
    }
    for(auto *child:pending)child->completed=true;
    poll();
  }
  if(slot->pins)return {};
  SDL_ReleaseGPUFence(device_,slot->fence);slot->fence=nullptr;++stats_.fence_releases;
  slot->sources.clear();
  slot->state=Slot::recording;
  slot->serial=++serial_;
  slot->completed=slot->cancel_requested=slot->download_queued=false;
  return {epoch_,token.output,slot->serial};
}
void ResourcePool::trim_graph(std::uint64_t output,unsigned reusable) {
  if(!DeviceOwner::is_native_thread() || lost_ || encoding_ || !alive_())return;
  poll();auto it=outputs_.find(output);if(it==outputs_.end())return;
  for(auto &slot:it->second->slots)if(slot.state==Slot::idle && slot.target) {
    if(reusable)--reusable;else reset(slot);
  }
}
bool ResourcePool::graph_upload_budget(std::uint64_t bytes,unsigned additions) {
  if(!DeviceOwner::is_native_thread() || lost_ || encoding_ || !alive_())return false;
  poll();
  const auto reserve=history_reserve(0,0);
  if(reserve>stats_.limit || bytes>stats_.limit-reserve)return false;
  bytes+=reserve;
  if(fits(stats_,bytes) && uploads_.capacity(additions))return true;
  uploads_.evict_idle();return fits(stats_,bytes) && uploads_.capacity(additions);
}
bool ResourcePool::prepare_graph_uploads(std::uint64_t output,const std::vector<FrozenDraw> &sources,std::uint64_t bytes,unsigned additions) {
  if(!DeviceOwner::is_native_thread() || lost_ || encoding_ || !alive_() || graph_uploads_.contains(output))return false;
  std::vector<UploadResult> images(sources.size());
  for(unsigned i=0;i<sources.size();++i)if(sources[i].frame) {
    images[i]=uploads_.lookup(sources[i],PixelEncoding::bgra_bytes);
    if(images[i])continue;
    if(std::string_view(images[i].reason)!="cache-miss")return false;
    // Count each immutable publication once, including repeated imports.
    bool duplicate=false;
    for(unsigned j=0;j<i;++j)if(sources[j].frame && sources[j].image==sources[i].image) {duplicate=true;break;}
    if(!duplicate) {
      std::uint64_t rgba=0;
      if (!rgba_resource_bytes(sources[i].image.layout.width,sources[i].image.layout.height,rgba) ||
          !add_upload_bytes(bytes,rgba)) return false;
      ++additions;
    }
  }
  if(!graph_upload_budget(bytes,additions))return false;
  for(unsigned i=0;i<sources.size();++i)if(sources[i].frame && !images[i]) {
    images[i]=uploads_.get(sources[i],PixelEncoding::bgra_bytes,UploadCache::Retention::frozen);
    if(!images[i]) {
      if(std::string_view(images[i].reason)=="submit"){abandon();lost_callback_();}
      return false;
    }
  }
  // Keep the reservation inside the device owner. A failed operation can
  // destroy its device before control returns to the graph caller.
  graph_uploads_.emplace(output,std::move(images));
  return true;
}
void ResourcePool::release_graph_uploads(std::uint64_t output) {
  if(DeviceOwner::is_native_thread() && !encoding_)graph_uploads_.erase(output);
}
bool ResourcePool::release(FrameToken token) {
  if (!DeviceOwner::is_native_thread() || encoding_) return false;
  auto *slot=find(token);if (!slot || slot->state!=Slot::submitted) return false;
  slot->released=true;poll();return true;
}
bool ResourcePool::retain_admission(FrameToken token,std::shared_ptr<const void> admission) {
  auto *slot=find(token);if(!slot || slot->state!=Slot::recording || slot->admission || !admission)return false;
  slot->admission=std::move(admission);return true;
}
ResourcePool::Present ResourcePool::present(FrameToken token,SDL_Window *window) {
  return present(token,window,nullptr);
}
ResourcePool::Present ResourcePool::present(FrameToken token,SDL_Window *window,const ReviewLayer *review) {
  return present(token,window,review,false);
}
ResourcePool::Present ResourcePool::present_contained(FrameToken token,SDL_Window *window) {
  return present(token,window,nullptr,true);
}
ResourcePool::Present ResourcePool::present(FrameToken token,SDL_Window *window,const ReviewLayer *review,bool contain) {
  if(!DeviceOwner::is_native_thread() || encoding_)return Present::failed;
  const auto window_binding=windows_.find(token.output);
  if(window_binding==windows_.end() || window_binding->second.window!=window ||
     window_binding->second.lifetime!=SDL_GetWindowID(window))return Present::failed;
  auto *slot=find(token);
  if(!slot || slot->state!=Slot::submitted || slot->released)return Present::failed;
  if(slot->width>8192 || slot->height>8192)return Present::failed;
#ifdef FREEJ_GPU_TESTING
  if(throw_present_)throw std::runtime_error("injected GPU presentation exception");
#endif
  int width=0,height=0;
  if(!SDL_GetWindowSizeInPixels(window,&width,&height))return Present::failed;
#ifdef FREEJ_GPU_TESTING
  if(defer_present_==2){defer_present_=0;width=height=0;}
#endif
  if(width<=0 || height<=0 || (SDL_GetWindowFlags(window)&SDL_WINDOW_MINIMIZED))
    return Present::deferred;
  const auto format=SDL_GetGPUSwapchainTextureFormat(device_,window);
  if(format==SDL_GPU_TEXTUREFORMAT_INVALID)return Present::failed;
  if(!presentation_ || presentation_->format!=format)
    presentation_=std::make_unique<Presentation>(device_,format);
  if(!presentation_->valid()){presentation_.reset();return Present::failed;}
  if(review && (!presentation_->prepare_texture(presentation_->overlay,true) || !review->overlay))return Present::failed;
  if(contain && !presentation_->prepare_texture(presentation_->contained,false))return Present::failed;
  auto *command=SDL_AcquireGPUCommandBuffer(device_);
  if(!command)return Present::failed;
  SDL_GPUTexture *swapchain=nullptr;Uint32 w=0,h=0;
  bool acquired=false;
#ifdef FREEJ_GPU_TESTING
  if(defer_present_==1){defer_present_=0;acquired=true;}
  else
#endif
  acquired=SDL_AcquireGPUSwapchainTexture(command,window,&swapchain,&w,&h);
  if(!acquired) {
    SDL_CancelGPUCommandBuffer(command);return Present::failed;
  }
  if(!swapchain) { SDL_CancelGPUCommandBuffer(command);return Present::deferred; }
  // All fallible pipeline creation precedes acquisition. An acquired command
  // must be submitted even when its render pass cannot be recorded.
  if(!w || !h || w>32768 || h>32768) {
    SDL_SubmitGPUCommandBuffer(command);return Present::failed;
  }
  namespace observation=freej_engine::observation;
  observation::Phase presenting(observation::Stage::present,contain);
  SDL_GPUColorTargetInfo target{};target.texture=swapchain;
  target.load_op=(review || contain)?SDL_GPU_LOADOP_CLEAR:SDL_GPU_LOADOP_DONT_CARE;target.store_op=SDL_GPU_STOREOP_STORE;
  target.clear_color={0,0,0,1};
  auto *render=SDL_BeginGPURenderPass(command,&target,1,nullptr);
  if(!render){SDL_SubmitGPUCommandBuffer(command);return Present::failed;}
  const float modulation[]={1,1,1,1};
  if(contain) {
    SDL_Rect box{0,0,int(w),int(h)};
    contain_layout_rect(box,slot->width,slot->height);
    const float transform[]={2.f*box.w/w,-2.f*box.h/h,2.f*box.x/w-1,1-2.f*box.y/h};
    SDL_BindGPUGraphicsPipeline(render,presentation_->contained);
    SDL_PushGPUVertexUniformData(command,0,transform,sizeof(transform));
    SDL_PushGPUFragmentUniformData(command,0,modulation,sizeof(modulation));
  } else {
    SDL_BindGPUGraphicsPipeline(render,presentation_->pipeline);
    const float transform[]={2,2,-1,-1};
    // Source extents are bounded by admission to 8192. The maximum fixed point
    // source coordinate and every shader product fit a signed 32-bit integer.
    const std::int32_t step[]={std::int32_t(std::uint64_t(slot->width)*65536/w),
                               std::int32_t(std::uint64_t(slot->height)*65536/h),0,0,0,0,0,0};
    const float image_transform[]={review?2.f*int(review->image.w)/w:2,review?-2.f*int(review->image.h)/h:2,
        review?2.f*int(review->image.x)/w-1:-1,review?1-2.f*int(review->image.y)/h:-1};
    const int rw=review?std::max(1,int(review->image.w)):1,rh=review?std::max(1,int(review->image.h)):1;
    const std::int32_t review_scale[]={std::int32_t(std::uint64_t(slot->width)*65536/rw),std::int32_t(std::uint64_t(slot->height)*65536/rh),1,0,
        review?int(review->image.x):0,review?int(review->image.y):0,rw,rh};
    SDL_PushGPUVertexUniformData(command,0,review?image_transform:transform,sizeof(transform));
    SDL_PushGPUFragmentUniformData(command,0,review?static_cast<const void*>(review_scale):static_cast<const void*>(step),review?sizeof(review_scale):sizeof(step));
  }
  const SDL_GPUTextureSamplerBinding binding{slot->target,presentation_->sampler};
  SDL_BindGPUFragmentSamplers(render,0,&binding,1);
  SDL_DrawGPUPrimitives(render,6,1,0,0);
  if(review) {
    SDL_BindGPUGraphicsPipeline(render,presentation_->overlay);
    SDL_PushGPUFragmentUniformData(command,0,modulation,sizeof(modulation));
    const float ui_transform[]={2,-2,-1,1};
    SDL_PushGPUVertexUniformData(command,0,ui_transform,sizeof(ui_transform));
    const SDL_GPUTextureSamplerBinding ui{review->overlay,presentation_->sampler};
    SDL_BindGPUFragmentSamplers(render,0,&ui,1);
    SDL_DrawGPUPrimitives(render,6,1,0,0);
  }
  SDL_EndGPURenderPass(render);
  // The new fence covers both the logical target and its presentation read.
  // Keep the slot unavailable until that read finishes, even after release.
  auto *fence=SDL_SubmitGPUCommandBufferAndAcquireFence(command);
  if(!fence){abandon();lost_callback_();return Present::failed;}
  if(slot->fence){SDL_ReleaseGPUFence(device_,slot->fence);++stats_.fence_releases;}
  slot->fence=fence;slot->completed=false;++stats_.fences;
  presenting.count(observation::Counter::calls,1);
  return Present::submitted;
}
ResourcePool::Completion ResourcePool::completion(FrameToken token) {
  if (!DeviceOwner::is_native_thread() || encoding_) return Completion::failed;
  auto *slot=find(token);
  if (!slot || slot->state!=Slot::submitted || slot->released) return Completion::failed;
  if (slot->completed) return Completion::ready;
  SDL_ClearError();
  const bool signalled=SDL_QueryGPUFence(device_,slot->fence);
  ++stats_.completion_queries;
#ifdef FREEJ_GPU_TESTING
  const bool failed=fail_wait_ || (!signalled && *SDL_GetError());
#else
  const bool failed=!signalled && *SDL_GetError();
#endif
  if (failed) {
    abandon();lost_callback_();return Completion::failed;
  }
#ifdef FREEJ_GPU_TESTING
  if (signalled && (hold_ || slot->held || held_outputs_.contains(token.output))) {
    ++stats_.held_signals;
    return Completion::pending;
  }
#endif
  slot->completed=signalled;
  return signalled ? Completion::ready : Completion::pending;
}
#ifdef FREEJ_GPU_TESTING
bool ResourcePool::hold_frame_for_test(FrameToken token,bool hold) {
  auto *slot=find(token);
  if (!slot || slot->state!=Slot::submitted || slot->completed || slot->released) return false;
  slot->held=hold;
  return true;
}
#endif
bool ResourcePool::read(FrameToken token,std::vector<unsigned char> &bytes,unsigned *nv12_stride) {
  if (!DeviceOwner::is_native_thread() || encoding_) return false;
  poll();auto *slot=find(token);
  if (!slot || !slot->completed || slot->released || !slot->download || !slot->download_queued ||
      (slot->nv12 && !nv12_stride)) return false;
#ifdef FREEJ_GPU_TESTING
  if (throw_read_) throw std::runtime_error("injected GPU readback exception");
#endif
  const auto count=slot->download_bytes();
  bytes.resize(count);
  const auto *mapped=SDL_MapGPUTransferBuffer(device_,slot->download,false);
  if (!mapped) return false;
  std::memcpy(bytes.data(),mapped,count);SDL_UnmapGPUTransferBuffer(device_,slot->download);
  if (nv12_stride) *nv12_stride=slot->nv12 ? slot->nv12->stride : 0;
  return true;
}
bool ResourcePool::materialize(FrameToken token,std::vector<unsigned char> &bytes) {
  if(!DeviceOwner::is_native_thread() || encoding_)return false;
  auto *slot=find(token);if(!slot || slot->state!=Slot::submitted || slot->released || slot->nv12)return false;
#ifdef FREEJ_GPU_TESTING
  if(throw_read_)throw std::runtime_error("injected GPU readback exception");
#endif
  const auto count=std::uint64_t(slot->width)*slot->height*4;
  if(!slot->download_queued) {
    if(!slot->download) {
      // Spend only this slot's reservation. Free bytes may belong to a
      // sibling that cannot exchange scratch for its own download.
      const auto required=count+history_reserve(token.output,0,slot);
      if(!fits(stats_,required)) {
        // Explicit CPU transition may wait. The completed target must
        // survive readback, but its scratch and inputs are no longer in use.
#ifdef FREEJ_GPU_TESTING
        if(fail_wait_){abandon();lost_callback_();return false;}
#endif
        if(!SDL_WaitForGPUFences(device_,true,&slot->fence,1)){abandon();lost_callback_();return false;}
#ifdef FREEJ_GPU_TESTING
        if(hold_)return false;
#endif
        slot->completed=true;poll();
        if(!fits(stats_,required) && slot->scratch) {
          SDL_ReleaseGPUTexture(device_,slot->scratch);slot->scratch=nullptr;released(stats_,count);
        }
        if(!fits(stats_,required)) {
          // Opaque copies have no scratch. Drop this submission's source
          // pins only after its fence. Other consumers and upload fences
          // still protect shared entries from eviction.
          slot->sources.clear();
          uploads_.evict_idle();
        }
        // A no-clear copy may have filled the ring. Its previous target
        // becomes idle only after the consuming fence above has signalled.
        if(!fits(stats_,required))trim_graph(token.output,0);
        if(!fits(stats_,required))return false;
      }
      const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,Uint32(count),0};
      if(allowed_allocation())slot->download=SDL_CreateGPUTransferBuffer(device_,&info);
      if(!slot->download)return false;
      allocated(stats_,count);
    }
    auto *command=SDL_AcquireGPUCommandBuffer(device_);if(!command)return false;
    auto *copy=SDL_BeginGPUCopyPass(command);
    if(!copy){SDL_CancelGPUCommandBuffer(command);++stats_.cancelled;return false;}
    const SDL_GPUTextureRegion from{slot->target,0,0,0,0,0,slot->width,slot->height,1};
    const SDL_GPUTextureTransferInfo to{slot->download,0,slot->width,slot->height};
    SDL_DownloadFromGPUTexture(copy,&from,&to);SDL_EndGPUCopyPass(copy);
    auto *fence=SDL_SubmitGPUCommandBufferAndAcquireFence(command);
    if(!fence){abandon();lost_callback_();return false;}
    if(slot->fence){SDL_ReleaseGPUFence(device_,slot->fence);++stats_.fence_releases;}
    slot->fence=fence;slot->completed=false;slot->download_queued=true;
    ++stats_.fences;++stats_.downloads;stats_.download_bytes+=count;stats_.download_logical_bytes+=count;
  }
#ifdef FREEJ_GPU_TESTING
  if(fail_wait_){abandon();lost_callback_();return false;}
#endif
  if(!SDL_WaitForGPUFences(device_,true,&slot->fence,1)){abandon();lost_callback_();return false;}
#ifdef FREEJ_GPU_TESTING
  if(hold_)return false;
#endif
  slot->completed=true;
  // Readback has already completed. Only the canvas is needed for display
  // or history. Let the next frame evict stale input uploads under pressure.
  if (slot->history) slot->sources.clear();
  poll();return read(token,bytes);
}
bool ResourcePool::bind_window(std::uint64_t output,SDL_Window *window) {
  if(!DeviceOwner::is_native_thread() || lost_ || !alive_() || !output || !window)return false;
  for(const auto &[id,bound]:windows_)if(bound.window==window && id!=output)return false;
  const auto lifetime=SDL_GetWindowID(window);if(!lifetime)return false;
  const auto [it,inserted]=windows_.emplace(output,WindowBinding{window,lifetime});
  return inserted || (it->second.window==window && it->second.lifetime==lifetime);
}
void ResourcePool::detach(std::uint64_t output) {
  if (!DeviceOwner::is_native_thread() || lost_ || !alive_()) return;
  windows_.erase(output);
  release_graph_uploads(output);
#ifdef FREEJ_GPU_TESTING
  held_outputs_.erase(output); // Detach ends the injected delay; real fences still gate retirement.
#endif
  auto it=outputs_.find(output);if (it==outputs_.end()) return;
  it->second->detached=true;
  for (auto &slot:it->second->slots) {
#ifdef FREEJ_GPU_TESTING
    slot.held=false;
#endif
    if (slot.state==Slot::recording) cancel({epoch_,output,slot.serial});
    if (slot.state==Slot::submitted) slot.released=true;
  }
  poll();
}
bool ResourcePool::drain() {
  if (!DeviceOwner::is_native_thread() || lost_ || encoding_ || (!destroying_ && !alive_())) return false;
  ++stats_.drains;
  for (auto &[id,output]:outputs_) for (auto &slot:output->slots) {
#ifdef FREEJ_GPU_TESTING
    if (slot.fence && fail_wait_) { abandon();if(!destroying_)lost_callback_();return false; }
#endif
    if (slot.fence && !SDL_WaitForGPUFences(device_,true,&slot.fence,1)) { abandon();if(!destroying_)lost_callback_();return false; }
    if (slot.fence) {
#ifdef FREEJ_GPU_TESTING
      if (!hold_) slot.completed=true;
#else
      slot.completed=true;
#endif
    }
  }
  if (!uploads_.drain()) { abandon();if(!destroying_)lost_callback_();return false; }
  return true;
}
void ResourcePool::abandon() {
  if (!DeviceOwner::is_native_thread()) throw std::logic_error("GPU abandonment requires native ownership");
  lost_=true;uploads_.abandon();
}
}
