#include "upload.h"
#include "device_owner.h"
#include "shader_registry.h"
#include "nv12_shader.h"
#include "../rgba_pixels.h"
#include <algorithm>
#include <chrono>
#include <cstring>
#include <limits>
#include <stdexcept>

namespace freej_gpu {
namespace {
struct ValidRows {
  std::size_t pitch = 0;
  Uint32 bytes = 0;
};

const char *validate(const ImageKey &key, PixelRows rows, ValidRows &valid) {
  const auto width = std::uint64_t(key.layout.width), height = std::uint64_t(key.layout.height);
  if (!key.incarnation || !key.generation || !width || !height || !rows.data)
    return "invalid-image";
  // Both the SDL transfer allocation size and packed byte count must fit Uint32.
  std::uint64_t bytes = 0;
  if (!rgba_resource_bytes(width, height, bytes))
    return "size-overflow";
  switch (key.layout.format) {
    case freej_engine::FrameFormat::rgba32:
    case freej_engine::FrameFormat::bgra32:
    case freej_engine::FrameFormat::argb32: break;
    default: return "invalid-format";
  }
  std::size_t pitch = 0;
  if (const auto *reason = freej_ops::check_rows(std::size_t(width * 4), key.layout.height,
        key.layout.stride_bytes, {rows.size, rows.first_row, rows.stride, rows.encoding}, pitch))
    return reason;
  switch (rows.encoding) {
    case PixelEncoding::native_argb_word:
    case PixelEncoding::rgba_bytes:
      if (key.layout.format != freej_engine::FrameFormat::rgba32) return "format-encoding-mismatch";
      break;
    case PixelEncoding::bgra_bytes:
      if (key.layout.format != freej_engine::FrameFormat::bgra32) return "format-encoding-mismatch";
      break;
    case PixelEncoding::argb_bytes:
      if (key.layout.format != freej_engine::FrameFormat::argb32) return "format-encoding-mismatch";
      break;
    default: return "invalid-encoding";
  }
  valid = {pitch, Uint32(bytes)};
  return nullptr;
}

void pack(void *destination, const ImageKey &key, PixelRows rows, ValidRows valid) {
  auto *output = static_cast<unsigned char *>(destination);
  const auto *input = static_cast<const unsigned char *>(rows.data);
  for (unsigned y = 0; y < key.layout.height; ++y) {
    const auto offset = rows.stride < 0 ? rows.first_row - std::size_t(y) * valid.pitch :
        rows.first_row + std::size_t(y) * valid.pitch;
    const auto *row = input + offset;
    for (unsigned x = 0; x < key.layout.width; ++x, output += 4, row += 4) {
      if (rows.encoding == PixelEncoding::native_argb_word) {
        std::uint32_t word;
        std::memcpy(&word, row, sizeof word);
        freej_pixels::pack_rgba(output, word);
      } else if (rows.encoding == PixelEncoding::rgba_bytes) std::memcpy(output, row, 4);
      else if (rows.encoding == PixelEncoding::bgra_bytes) {
        output[0] = row[2]; output[1] = row[1]; output[2] = row[0]; output[3] = row[3];
      } else {
        output[0] = row[1]; output[1] = row[2]; output[2] = row[3]; output[3] = row[0];
      }
    }
  }
}
}

struct UploadCache::Entry {
  ImageKey key;
  PixelEncoding encoding;
  SDL_GPUDevice *device = nullptr;
  SDL_GPUTexture *texture = nullptr;
  SDL_GPUTexture *planes = nullptr;
  std::uint64_t plane_bytes=0;
  unsigned plane_width=0,plane_height=0;
  SDL_GPUTransferBuffer *transfer = nullptr;
  SDL_GPUCommandBuffer *command = nullptr;
  SDL_GPUFence *fence = nullptr;
  ResourceStats *budget = nullptr;
  std::uint64_t bytes = 0;
  bool abandoned = false;
  bool frozen = false;
  bool retained_svg = false;
  std::weak_ptr<const freej_engine::Frame> svg_publication;
  bool compatible(const ImageKey &other) const {
    return key.epoch==other.epoch && key.layout.format==other.layout.format &&
           key.layout.width==other.layout.width && key.layout.height==other.layout.height;
  }
  ~Entry() {
    if (command) SDL_CancelGPUCommandBuffer(command);
    if (fence) {
      if (!abandoned) SDL_WaitForGPUFences(device, true, &fence, 1);
      SDL_ReleaseGPUFence(device, fence);
      if (budget) ++budget->fence_releases;
    }
    // SDL releases the underlying allocation once all submitted references end.
    if (transfer) { SDL_ReleaseGPUTransferBuffer(device, transfer); if (budget) released(*budget,plane_bytes?plane_bytes:bytes); }
    if (planes) { SDL_ReleaseGPUTexture(device,planes); if(budget)released(*budget,plane_bytes); }
    if (texture) { SDL_ReleaseGPUTexture(device, texture); if (budget) released(*budget, bytes); }
  }
};

struct UploadCache::Nv12Pipeline {
  SDL_GPUDevice *device;
  SDL_GPUShader *vertex=nullptr,*fragment=nullptr;
  SDL_GPUGraphicsPipeline *pipeline=nullptr;
  SDL_GPUSampler *sampler=nullptr;
  explicit Nv12Pipeline(SDL_GPUDevice *gpu):device(gpu) {
    vertex=SDL_CreateGPUShader(device,&freej::gpu::shader_assets()[4].info);
    SDL_GPUShaderCreateInfo shader{};
    shader.code=nv12_spirv;shader.code_size=sizeof(nv12_spirv);shader.entrypoint="main";
    shader.format=SDL_GPU_SHADERFORMAT_SPIRV;shader.stage=SDL_GPU_SHADERSTAGE_FRAGMENT;
    shader.num_samplers=1;shader.num_uniform_buffers=1;
    fragment=SDL_CreateGPUShader(device,&shader);
    if(vertex && fragment) {
      SDL_GPUGraphicsPipelineCreateInfo info{};info.vertex_shader=vertex;info.fragment_shader=fragment;
      info.primitive_type=SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
      SDL_GPUColorTargetDescription color{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,{}};
      info.target_info={&color,1,SDL_GPU_TEXTUREFORMAT_INVALID,false};
      pipeline=SDL_CreateGPUGraphicsPipeline(device,&info);
    }
    SDL_GPUSamplerCreateInfo sample{};
    sample.address_mode_u=sample.address_mode_v=sample.address_mode_w=SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler=SDL_CreateGPUSampler(device,&sample);
  }
  ~Nv12Pipeline() {
    if(sampler)SDL_ReleaseGPUSampler(device,sampler);
    if(pipeline)SDL_ReleaseGPUGraphicsPipeline(device,pipeline);
    if(fragment)SDL_ReleaseGPUShader(device,fragment);
    if(vertex)SDL_ReleaseGPUShader(device,vertex);
  }
  bool valid()const{return vertex && fragment && pipeline && sampler;}
};

UploadCache::UploadCache(SDL_GPUDevice *device, std::uint64_t epoch, UploadCounters &counters, ResourceStats *budget)
    : device_(device), epoch_(epoch), counters_(counters), budget_(budget) {
  if (!device || !epoch || !DeviceOwner::is_native_thread())
    throw std::logic_error("upload cache requires an admitted native GPU operation");
}
UploadCache::~UploadCache() {
  if (!DeviceOwner::is_native_thread()) std::terminate();
  for (const auto &entry : entries_) if (entry.use_count()!=1) std::terminate();
}

bool UploadCache::drain() {
  if (!DeviceOwner::is_native_thread()) return false;
  for (const auto &entry : entries_) if (entry->fence) {
    if (!SDL_WaitForGPUFences(device_, true, &entry->fence, 1)) return false;
    SDL_ReleaseGPUFence(device_, entry->fence);
    if (budget_) ++budget_->fence_releases;
    entry->fence = nullptr;
  }
  return true;
}

void UploadCache::poll() {
  if (!DeviceOwner::is_native_thread()) return;
#ifdef FREEJ_GPU_TESTING
  if (hold_completions_) return;
#endif
  for (const auto &entry : entries_) if (entry->fence && SDL_QueryGPUFence(device_, entry->fence)) {
    SDL_ReleaseGPUFence(device_, entry->fence); entry->fence=nullptr;
    if (budget_) ++budget_->fence_releases;
  }
  std::erase_if(entries_, [](const auto &entry) {
    return entry->retained_svg && entry->svg_publication.expired() && entry.use_count() == 1 && !entry->fence;
  });
}
void UploadCache::abandon() {
  if (!DeviceOwner::is_native_thread()) throw std::logic_error("native resource abandonment required");
  for (const auto &entry : entries_) entry->abandoned=true;
}
void UploadCache::evict_idle(const std::vector<FrozenDraw> &preserve) {
  if (!DeviceOwner::is_native_thread()) return;
  for (auto it=entries_.begin(); it!=entries_.end();) {
    bool keep=false;
    for (const auto &draw : preserve) if (draw.image==(*it)->key) keep=true;
    if (!keep && it->use_count()==1 && !(*it)->fence) it=entries_.erase(it); else ++it;
  }
}
void UploadCache::evict_idle() {
  if(!DeviceOwner::is_native_thread())return;
  for(auto it=entries_.begin();it!=entries_.end();) {
    if(it->use_count()==1 && !(*it)->fence)it=entries_.erase(it);else ++it;
  }
}
UploadResult UploadCache::lookup(const FrozenDraw &draw, PixelEncoding encoding) {
  if (!DeviceOwner::is_native_thread()) return {nullptr,"owner-thread"};
  if (!draw.frame || !draw.cpu_reason.empty()) return {nullptr,"cpu-only-snapshot"};
  const auto &f=*draw.frame;
  if (!(draw.image==ImageKey{f.source_incarnation,epoch_,f.generation,f.layout})) return {nullptr,"snapshot-key-mismatch"};
  if(f.planes) {
    if(encoding!=PixelEncoding::native_argb_word || !f.source_incarnation || !f.generation || f.layout.format!=freej_engine::FrameFormat::rgba32 ||
       f.layout.stride_bytes!=std::size_t(f.layout.width)*4 ||
       !f.planes->valid() || f.planes->visible_width()!=f.layout.width || f.planes->visible_height()!=f.layout.height)
      return {nullptr,"invalid-nv12"};
    if(f.planes->height+(f.planes->height+1)/2>8192)return {nullptr,"nv12-packed-extent"};
    for(const auto &entry:entries_)if(entry->key==draw.image) {
      if(!entry->planes)return {nullptr,"encoding-key-conflict"};
      ++counters_.cache_hits;return {entry->texture,"none",entry};
    }
    return {nullptr,"cache-miss"};
  }
  if (f.pixels.size()>std::numeric_limits<std::size_t>::max()/4 ||
      f.layout.stride_bytes>std::uint64_t(std::numeric_limits<std::int64_t>::max())) return {nullptr,"size-overflow"};
  ValidRows valid;
  if (const auto *reason=validate(draw.image,{f.pixels.data(),f.pixels.size()*4,0,std::int64_t(f.layout.stride_bytes),encoding},valid)) return {nullptr,reason};
  for (const auto &entry : entries_) if (entry->key==draw.image) {
    if (entry->planes || entry->encoding!=encoding) return {nullptr,"encoding-key-conflict"};
    ++counters_.cache_hits; return {entry->texture,"none",entry};
  }
  return {nullptr,"cache-miss"};
}
UploadCache::Entries::iterator UploadCache::reusable_rgba(const ImageKey &key,const std::vector<Entry*> &claimed,bool allow_frozen) {
  auto streaming=entries_.end(), frozen=entries_.end();
  for (auto it=entries_.begin();it!=entries_.end();++it) {
    const auto &entry=*it;
    if (entry->planes || entry.use_count()!=1 || entry->fence || !entry->compatible(key) ||
        std::find(claimed.begin(),claimed.end(),entry.get())!=claimed.end()) continue;
    // Keep an unrelated frozen publication unless there is allocation pressure.
    if (entry->key.incarnation==key.incarnation) return it;
    if (!entry->frozen && streaming==entries_.end()) streaming=it;
    if (entry->frozen && frozen==entries_.end()) frozen=it;
  }
  return streaming!=entries_.end() || !allow_frozen ? streaming : frozen;
}

UploadCache::Estimate UploadCache::estimate(const std::vector<FrozenDraw> &draws) {
  if (!DeviceOwner::is_native_thread()) return {0,"owner-thread"};
  if (draws.size()>256) return {0,"draw-limit"};
  std::vector<Entry*> claimed;
  std::vector<ImageKey> requested;
  Estimate result;
  std::size_t additions=0;
  for(const auto &draw:draws)if(!draw.frame)return {0,"missing-frame"};
  for (const auto &draw : draws) for (const auto &entry : entries_)
    if (entry->key==draw.image) claimed.push_back(entry.get());
  for (const auto &draw : draws) {
    bool duplicate=false; for (const auto &k : requested) if (k==draw.image) duplicate=true;
    if (duplicate) continue;
    requested.push_back(draw.image);
    bool found=false; for (const auto &entry : entries_) if (entry->key==draw.image) found=true;
    if (found) continue;
    const auto &planes=draw.frame->planes;
    const auto reusable=planes ? std::find_if(entries_.begin(),entries_.end(),[&](const auto &entry) {
      return entry.use_count()==1 && !entry->fence && entry->planes && entry->compatible(draw.image) &&
             entry->plane_width==planes->pitch() && entry->plane_height==planes->height+(planes->height+1)/2 &&
             std::find(claimed.begin(),claimed.end(),entry.get())==claimed.end();
    }) : reusable_rgba(draw.image,claimed,false);
    if (reusable!=entries_.end()) {
      claimed.push_back(reusable->get());
      continue;
    }
    if (entries_.size()+ ++additions>256) return {0,"source-limit"};
    std::uint64_t rgba=0;
    if (!rgba_resource_bytes(draw.image.layout.width,draw.image.layout.height,rgba) ||
        !add_upload_bytes(result.bytes,rgba,planes ? planes->upload_bytes() : 0))
      return {0,"size-overflow"};
  }
  return result;
}

UploadResult UploadCache::get(const FrozenDraw &draw, PixelEncoding encoding, Retention retention) {
  if (!draw.cpu_reason.empty() || !draw.frame) return {nullptr, "cpu-only-snapshot"};
  const auto &frame = *draw.frame;
  const ImageKey expected{frame.source_incarnation, draw.image.epoch, frame.generation, frame.layout};
  if (!(draw.image == expected) ||
      (encoding==PixelEncoding::native_argb_word && frame.layout.format!=freej_engine::FrameFormat::rgba32))
    return {nullptr, "snapshot-key-mismatch"};
  if(frame.planes)return encoding==PixelEncoding::native_argb_word ? get_nv12(draw) : UploadResult{nullptr,"invalid-nv12"};
  if (frame.pixels.size() > std::numeric_limits<std::size_t>::max() / 4 ||
      frame.layout.stride_bytes > std::uint64_t(std::numeric_limits<std::int64_t>::max()))
    return {nullptr, "size-overflow"};
  auto result = get(draw.image, {frame.pixels.data(), frame.pixels.size() * 4, 0,
      std::int64_t(frame.layout.stride_bytes), encoding}, frame.retained_svg ? Retention::frozen : retention);
  if (result && frame.retained_svg) {
    auto *entry = static_cast<Entry *>(result.lifetime.get());
    entry->retained_svg = true;
    entry->svg_publication = draw.frame;
  }
  return result;
}

UploadResult UploadCache::get(const ImageKey &key, PixelRows rows, Retention retention) {
  if (!DeviceOwner::is_native_thread()) return {nullptr, "owner-thread"};
  if (key.epoch != epoch_) return {nullptr, "stale-epoch"};
  ValidRows valid;
  if (const auto *reason = validate(key, rows, valid)) return {nullptr, reason};
  for (const auto &entry : entries_) if (entry->key == key) {
    if (entry->planes || entry->encoding != rows.encoding) return {nullptr, "encoding-key-conflict"};
    entry->frozen|=retention==Retention::frozen;
    ++counters_.cache_hits;
    return {entry->texture, "none", entry};
  }
  // Reserve host bookkeeping before making driver allocations or submitting.
  std::shared_ptr<Entry> entry;
  if (budget_) {
    std::uint64_t bytes=0;
    if (!add_upload_bytes(bytes,valid.bytes)) return {nullptr,"size-overflow"};
    poll();
    const auto reusable=reusable_rgba(key,{},!fits(*budget_,bytes) || entries_.size()>=256);
    if(reusable!=entries_.end()) {
      entry=std::move(*reusable);
      entries_.erase(reusable);
    }
    if (!entry && !fits(*budget_,bytes)) return {nullptr,"byte-budget"};
    if (!entry && entries_.size()>=256) return {nullptr,"source-limit"};
  }
  try {
    if (!entry) entry = std::make_shared<Entry>();
    entries_.reserve(entries_.size() + 1);
  } catch (const std::bad_alloc &) { return {nullptr, "host-allocation"}; }
  entry->key = key; entry->encoding = rows.encoding; entry->device = device_;
  entry->frozen=retention==Retention::frozen;
  entry->retained_svg = false;
  entry->svg_publication.reset();
  entry->budget=budget_; entry->bytes=valid.bytes;
  SDL_GPUTextureCreateInfo texture{};
  texture.type = SDL_GPU_TEXTURETYPE_2D;
  texture.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
  texture.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER;
  texture.width = key.layout.width; texture.height = key.layout.height;
  texture.layer_count_or_depth = 1; texture.num_levels = 1;
  const auto start = std::chrono::steady_clock::now();
  const bool new_texture=!entry->texture, new_transfer=!entry->transfer;
  if (new_texture) entry->texture = SDL_CreateGPUTexture(device_, &texture);
  if (!entry->texture) return {nullptr, "texture-create"};
  if (new_texture) { ++counters_.texture_allocations; if (budget_) allocated(*budget_,valid.bytes); }
  const SDL_GPUTransferBufferCreateInfo transfer{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, valid.bytes, 0};
  if (new_transfer) entry->transfer = SDL_CreateGPUTransferBuffer(device_, &transfer);
  if (!entry->transfer) return {nullptr, "transfer-create"};
  if (new_transfer) { ++counters_.transfer_allocations; if (budget_) allocated(*budget_,valid.bytes); }
  void *mapped = SDL_MapGPUTransferBuffer(device_, entry->transfer, false);
  if (!mapped) return {nullptr, "upload-map"};
  pack(mapped, key, rows, valid);
  SDL_UnmapGPUTransferBuffer(device_, entry->transfer);
  entry->command = SDL_AcquireGPUCommandBuffer(device_);
  if (!entry->command) return {nullptr, "command-acquire"};
  auto *copy = SDL_BeginGPUCopyPass(entry->command);
  if (!copy) return {nullptr, "copy-begin"};
  const SDL_GPUTextureTransferInfo source{entry->transfer, 0, key.layout.width, key.layout.height};
  const SDL_GPUTextureRegion destination{entry->texture, 0, 0, 0, 0, 0, key.layout.width, key.layout.height, 1};
  SDL_UploadToGPUTexture(copy, &source, &destination, false);
  SDL_EndGPUCopyPass(copy);
  auto *submitted = entry->command;
  entry->command = nullptr; // Submit consumes even on failure.
  entry->fence = SDL_SubmitGPUCommandBufferAndAcquireFence(submitted);
  if (!entry->fence) return {nullptr, "submit"};
  if (budget_) ++budget_->fences;
  const auto result = UploadResult{entry->texture, "none", entry};
  entries_.push_back(std::move(entry));
  ++counters_.upload_record.calls;
  counters_.upload_record.ns += std::chrono::duration_cast<std::chrono::nanoseconds>(
      std::chrono::steady_clock::now() - start).count();
  counters_.upload_bytes += valid.bytes;
  return result;
}

UploadResult UploadCache::get_nv12(const FrozenDraw &draw) {
  const auto start=std::chrono::steady_clock::now();
  if(!DeviceOwner::is_native_thread())return {nullptr,"owner-thread"};
  if(draw.image.epoch!=epoch_)return {nullptr,"stale-epoch"};
  const auto cached=lookup(draw);
  if(cached || std::string(cached.reason)!="cache-miss")return cached;
  const auto &p=*draw.frame->planes;
  std::uint64_t bytes=0,required=0;
  const auto packed=p.upload_bytes();
  if(packed>UINT32_MAX || !rgba_resource_bytes(draw.image.layout.width,draw.image.layout.height,bytes) ||
     !add_upload_bytes(required,bytes,packed))return {nullptr,"size-overflow"};
  std::shared_ptr<Entry> entry;
  if(budget_) {
    poll();
    for(auto it=entries_.begin();it!=entries_.end();++it) {
      if(it->use_count()==1 && !(*it)->fence && (*it)->planes &&
         (*it)->plane_width==p.pitch() && (*it)->plane_height==p.height+(p.height+1)/2 &&
         (*it)->compatible(draw.image)) {
        entry=std::move(*it);entries_.erase(it);break;
      }
    }
    if(!entry && !fits(*budget_,required))return {nullptr,"byte-budget"};
  }
  if(!entry && entries_.size()>=256)return {nullptr,"source-limit"};
  if(!nv12_pipeline_)nv12_pipeline_=std::make_shared<Nv12Pipeline>(device_);
  if(!nv12_pipeline_->valid())return {nullptr,"nv12-pipeline"};
  if(!entry)entry=std::make_shared<Entry>();
  entries_.reserve(entries_.size()+1);
  entry->key=draw.image;entry->encoding=PixelEncoding::native_argb_word;
  entry->device=device_;entry->budget=budget_;entry->bytes=bytes;entry->plane_bytes=packed;
  entry->plane_width=p.pitch();entry->plane_height=p.height+(p.height+1)/2;
  SDL_GPUTextureCreateInfo texture{};
  texture.type=SDL_GPU_TEXTURETYPE_2D;texture.format=SDL_GPU_TEXTUREFORMAT_R8_UNORM;
  texture.usage=SDL_GPU_TEXTUREUSAGE_SAMPLER;texture.width=p.pitch();
  texture.height=p.height+(p.height+1)/2;texture.layer_count_or_depth=1;texture.num_levels=1;
  const bool new_planes=!entry->planes,new_texture=!entry->texture,new_transfer=!entry->transfer;
  if(new_planes)entry->planes=SDL_CreateGPUTexture(device_,&texture);
  if(!entry->planes)return {nullptr,"nv12-plane-texture"};
  if(new_planes){++counters_.texture_allocations;if(budget_)allocated(*budget_,packed);}
  texture.format=SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;texture.width=draw.image.layout.width;
  texture.height=draw.image.layout.height;texture.usage=SDL_GPU_TEXTUREUSAGE_COLOR_TARGET|SDL_GPU_TEXTUREUSAGE_SAMPLER;
  if(new_texture)entry->texture=SDL_CreateGPUTexture(device_,&texture);
  if(!entry->texture)return {nullptr,"nv12-rgb-texture"};
  if(new_texture){++counters_.texture_allocations;if(budget_)allocated(*budget_,bytes);}
  SDL_GPUTransferBufferCreateInfo transfer{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,Uint32(packed),0};
  if(new_transfer)entry->transfer=SDL_CreateGPUTransferBuffer(device_,&transfer);
  if(!entry->transfer)return {nullptr,"nv12-transfer"};
  if(new_transfer){++counters_.transfer_allocations;if(budget_)allocated(*budget_,packed);}
  auto *mapped=static_cast<unsigned char*>(SDL_MapGPUTransferBuffer(device_,entry->transfer,false));
  if(!mapped)return {nullptr,"nv12-map"};
  for(unsigned row=0;row<p.height;++row) {
    std::memcpy(mapped+std::size_t(row)*p.pitch(),p.y.data()+std::size_t(row)*p.width,p.width);
    if(p.pitch()>p.width)mapped[std::size_t(row)*p.pitch()+p.width]=0;
  }
  std::memcpy(mapped+std::size_t(p.height)*p.pitch(),p.uv.data(),p.uv.size());
  SDL_UnmapGPUTransferBuffer(device_,entry->transfer);
  entry->command=SDL_AcquireGPUCommandBuffer(device_);
  if(!entry->command)return {nullptr,"command-acquire"};
  auto *copy=SDL_BeginGPUCopyPass(entry->command);
  if(!copy)return {nullptr,"copy-begin"};
  SDL_GPUTextureTransferInfo source{entry->transfer,0,p.pitch(),p.height+(p.height+1)/2};
  SDL_GPUTextureRegion destination{entry->planes,0,0,0,0,0,p.pitch(),p.height+(p.height+1)/2,1};
  SDL_UploadToGPUTexture(copy,&source,&destination,false);SDL_EndGPUCopyPass(copy);
  SDL_GPUColorTargetInfo target{};target.texture=entry->texture;
  target.load_op=SDL_GPU_LOADOP_DONT_CARE;target.store_op=SDL_GPU_STOREOP_STORE;
  auto *pass=SDL_BeginGPURenderPass(entry->command,&target,1,nullptr);
  if(!pass)return {nullptr,"nv12-render-pass"};
  SDL_BindGPUGraphicsPipeline(pass,nv12_pipeline_->pipeline);
  const float vertices[]={2,-2,-1,1};
  const int metadata[]={int(p.height),int(p.left),int(p.top),int(p.full)|(int(p.bt709)<<1)};
  SDL_PushGPUVertexUniformData(entry->command,0,vertices,sizeof(vertices));
  SDL_PushGPUFragmentUniformData(entry->command,0,metadata,sizeof(metadata));
  const SDL_GPUTextureSamplerBinding binding{entry->planes,nv12_pipeline_->sampler};
  SDL_BindGPUFragmentSamplers(pass,0,&binding,1);SDL_DrawGPUPrimitives(pass,6,1,0,0);
  SDL_EndGPURenderPass(pass);
  auto *command=entry->command;entry->command=nullptr;
  entry->fence=SDL_SubmitGPUCommandBufferAndAcquireFence(command);
  if(!entry->fence)return {nullptr,"submit"};
  if(budget_)++budget_->fences;
  entries_.push_back(entry);
  ++counters_.upload_record.calls;counters_.upload_bytes+=packed;
  counters_.upload_record.ns+=std::chrono::duration_cast<std::chrono::nanoseconds>(
    std::chrono::steady_clock::now()-start).count();
  ++counters_.nv12_uploads;++counters_.nv12_conversions;
  return {entry->texture,"none",entry};
}
}
