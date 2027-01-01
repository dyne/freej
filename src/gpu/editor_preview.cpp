#include "editor_preview.h"
#include "shader_registry.h"
#include "picture_operation.h"
#include "placement_pipeline.h"
#include <stdexcept>
namespace freej_gpu {
class EditorRenderer {
  SDL_GPUDevice *device_;
  SDL_GPUShader *vertex_=nullptr,*fragment_=nullptr;
  SDL_GPUGraphicsPipeline *pipeline_=nullptr;
  SDL_GPUShader *overlay_fragment_=nullptr;
  SDL_GPUGraphicsPipeline *overlay_pipeline_=nullptr;
  SDL_GPUSampler *sampler_=nullptr;
  void clear() {
    if(sampler_)SDL_ReleaseGPUSampler(device_,sampler_);
    if(overlay_pipeline_)SDL_ReleaseGPUGraphicsPipeline(device_,overlay_pipeline_);
    if(overlay_fragment_)SDL_ReleaseGPUShader(device_,overlay_fragment_);
    if(pipeline_)SDL_ReleaseGPUGraphicsPipeline(device_,pipeline_);
    if(fragment_)SDL_ReleaseGPUShader(device_,fragment_);
    if(vertex_)SDL_ReleaseGPUShader(device_,vertex_);
  }
  static void check(bool ok){if(!ok)throw std::runtime_error(SDL_GetError());}
  static void copy_canvas(SDL_GPUCommandBuffer *command,SDL_GPUTexture *from,SDL_GPUTexture *to,
      unsigned width,unsigned height) {
    auto *copy=SDL_BeginGPUCopyPass(command);check(copy);
    const SDL_GPUTextureLocation source{from,0,0,0,0,0},target{to,0,0,0,0,0};
    SDL_CopyGPUTextureToTexture(copy,&source,&target,width,height,1,false);
    SDL_EndGPUCopyPass(copy);
  }
public:
  explicit EditorRenderer(SDL_GPUDevice *device):device_(device) {
    try {
      auto assets=freej::gpu::shader_assets();
      vertex_=SDL_CreateGPUShader(device_,&assets[4].info);check(vertex_);
      fragment_=SDL_CreateGPUShader(device_,&assets[11].info);check(fragment_);
      SDL_GPUGraphicsPipelineCreateInfo info{};info.vertex_shader=vertex_;info.fragment_shader=fragment_;
      info.primitive_type=SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
      SDL_GPUColorTargetDescription color{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,{}};
      info.target_info={&color,1,SDL_GPU_TEXTUREFORMAT_INVALID,false};pipeline_=SDL_CreateGPUGraphicsPipeline(device_,&info);check(pipeline_);
      SDL_GPUSamplerCreateInfo sample{};sample.address_mode_u=sample.address_mode_v=sample.address_mode_w=SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
      sampler_=SDL_CreateGPUSampler(device_,&sample);check(sampler_);
    }catch(...){clear();throw;}
  }
  ~EditorRenderer(){clear();}
  void prepare_overlays() {
    if(overlay_pipeline_)return;
    if(!overlay_fragment_) {
      auto assets=freej::gpu::shader_assets();
      overlay_fragment_=SDL_CreateGPUShader(device_,&assets[3].info);
      check(overlay_fragment_);
    }
    overlay_pipeline_=freej::gpu::create_placement_pipeline(device_,vertex_,overlay_fragment_);
    check(overlay_pipeline_);
  }
  std::uint64_t encode(SDL_GPUCommandBuffer *command,SDL_GPUTexture *target,SDL_GPUTexture *scratch,
      const freej_edit::SequencePreview &preview,const std::vector<SDL_GPUTexture*> &sources) {
    if(preview.cpu_frame) {
      if(sources.size()!=1)throw std::runtime_error("editor CPU picture bindings");
      copy_canvas(command,sources.front(),target,preview.width,preview.height);
      return 0;
    }
    auto *previous=preview.draws.size()%2?scratch:target;
    SDL_GPUColorTargetInfo color{};color.texture=previous;color.load_op=SDL_GPU_LOADOP_CLEAR;color.store_op=SDL_GPU_STOREOP_STORE;
    color.clear_color={0,0,0,preview.transparent?0.f:1.f};
    std::size_t binding=0;
    if(preview.background)copy_canvas(command,sources[binding++],previous,preview.width,preview.height);
    else {
      auto *pass=SDL_BeginGPURenderPass(command,&color,1,nullptr);check(pass);SDL_EndGPURenderPass(pass);
    }
    const auto last_native=std::find_if(preview.draws.rbegin(),preview.draws.rend(),
        [](const auto &draw) { return !draw.straight_alpha; }).base();
    for(std::size_t i=0;i<preview.draws.size();++i) {
      const auto &item=preview.draws[i];
      const auto &draw=item.draw;auto *next=previous==target?scratch:target;
      color.texture=next;color.load_op=SDL_GPU_LOADOP_DONT_CARE;
      auto *pass=SDL_BeginGPURenderPass(command,&color,1,nullptr);check(pass);
      constexpr float transform[]={2,-2,-1,1};
      SDL_PushGPUVertexUniformData(command,0,transform,sizeof(transform));
      if(item.straight_alpha) {
        SDL_BindGPUGraphicsPipeline(pass,overlay_pipeline_);
        const auto w=int(preview.width),h=int(preview.height);
        // Existing placement shader mode 3 reads straight RGBA and applies
        // exact source-over. Equal source/destination extents map 1:1.
        const std::int32_t operation[]={0,0,3,0,w,h,0,0,0,0,w,h,0,0,255,0,0,0,0,0};
        SDL_PushGPUFragmentUniformData(command,0,operation,sizeof(operation));
        const SDL_GPUTextureSamplerBinding bindings[]={{sources[binding++],sampler_},{previous,sampler_}};
        SDL_BindGPUFragmentSamplers(pass,0,bindings,2);
      } else {
        SDL_BindGPUGraphicsPipeline(pass,pipeline_);
        const auto n=std::uint64_t(draw.alpha.num),d=std::uint64_t(draw.alpha.den);
        // Trailing byte-alpha contributions cannot create hidden RGB at zero
        // alpha, so normalization can happen at the last native draw.
        const std::uint32_t operation[]={std::uint32_t(n),std::uint32_t(n>>32),std::uint32_t(d),std::uint32_t(d>>32),
          std::uint32_t(draw.placement.rotation==90 || draw.placement.rotation==270),
          std::uint32_t(preview.normalize_hidden && preview.draws.begin()+i+1==last_native),0,0};
        SDL_PushGPUFragmentUniformData(command,0,operation,sizeof(operation));
        const SDL_GPUTextureSamplerBinding bindings[]={{sources[binding],sampler_},{previous,sampler_},{sources[binding+1],sampler_}};
        binding+=2;
        SDL_BindGPUFragmentSamplers(pass,0,bindings,3);
      }
      SDL_DrawGPUPrimitives(pass,6,1,0,0);SDL_EndGPURenderPass(pass);previous=next;
    }
    return preview.draws.size();
  }
};
FrameAdmission render_editor_preview(DeviceOwner &owner,std::uint64_t output,const freej_edit::SequencePreview &preview,
                                    bool download,std::shared_ptr<const void> admission,unsigned slots,bool prefer_nv12) {
  if(!output || !preview.width || !preview.height || preview.width>8192 || preview.height>8192 || preview.draws.size()>128)return {{},"editor-extent"};
  const auto canvas=[&](const auto &frame) {
    return frame && frame->layout.width==preview.width && frame->layout.height==preview.height && !frame->planes;
  };
  if(preview.cpu_frame && (!preview.draws.empty() || preview.background || !canvas(preview.cpu_frame)))return {{},"editor-cpu-view"};
  if(preview.background && !canvas(preview.background))return {{},"editor-background"};
  bool overlays=false;
  for(const auto &draw:preview.draws) {
    if(draw.straight_alpha) {
      if(!canvas(draw.source) || draw.coordinates || draw.draw.alpha!=freej_edit::Rational(1))return {{},"editor-overlay"};
      overlays=true;continue;
    }
    if(!draw.source || !draw.coordinates || draw.draw.alpha.num<0 || draw.draw.alpha.den<1 || draw.draw.alpha.den<draw.draw.alpha.num ||
       draw.source->layout.width>8192 || draw.source->layout.height>8192 || draw.coordinates->layout.height!=2 ||
       draw.coordinates->layout.width<std::max(preview.width,preview.height))return {{},"editor-draw"};
  }
  if(!DeviceOwner::is_native_thread() || owner.state()!=DeviceState::ready)return {{},"owner-unavailable"};
  FrameAdmission result{{},"owner-unavailable"};const auto epoch=owner.generation();
  picture_operation(owner,epoch,[&](auto *device) {
    std::vector<FrozenDraw> sources;
    const auto add=[&](const auto &frame,bool retain=false) {
      FrozenDraw frozen;frozen.frame=frame;frozen.image={frame->source_incarnation,epoch,frame->generation,frame->layout};
      frozen.retain_upload=retain;
      sources.push_back(std::move(frozen));
    };
    if(preview.cpu_frame)add(preview.cpu_frame);
    if(preview.background)add(preview.background,true);
    for(const auto &draw:preview.draws) {
      add(draw.source,draw.retain_upload);
      if(draw.coordinates)add(draw.coordinates);
    }
    auto &pool=owner.resources(epoch);
    result=pool.begin(output,preview.width,preview.height,download,sources,!preview.cpu_frame,slots,ResourcePool::Target::editor,prefer_nv12);
    if(!result.token)return;
    if(admission && !pool.retain_admission(result.token,std::move(admission))) {pool.cancel(result.token);result={{},"editor-admission"};return;}
    try {
      if(!owner.editor_renderer_){owner.editor_renderer_=std::make_shared<EditorRenderer>(device);++owner.editor_pipeline_builds_;}
      if(overlays)owner.editor_renderer_->prepare_overlays();
      std::uint64_t draws=0;
      const auto encode=[&](auto *command,auto *target,auto *scratch,const auto &textures) {
        draws=owner.editor_renderer_->encode(command,target,scratch,preview,textures);
      };
      const bool submitted=preview.cpu_frame ?
          pool.submit(result.token,[&](auto *command,auto *target,const auto &textures) {
            encode(command,target,static_cast<SDL_GPUTexture*>(nullptr),textures);
          }) : pool.submit_composite(result.token,encode);
      if(submitted) {
        owner.editor_draws_+=draws;
      } else {
        pool.cancel(result.token);result={{},"editor-submit"};
      }
    }catch(...){pool.cancel(result.token);throw;}
  });return result;
}
std::shared_ptr<const freej_edit::SequencePreview> prepared_editor_picture(const freej_engine::CompositionLease &completed) {
  if(!completed || completed->prepared_views.size()!=1 || !completed->views.empty())return {};
  const auto &prepared=completed->prepared_views.front();
  if(!prepared || prepared->request!=completed->request || std::strcmp(prepared->kind,"freej-editor-sequence"))
    return {};
  const auto data=std::static_pointer_cast<const freej_edit::SequencePreview>(prepared->payload);
  return data && data->request==completed->request ? data : nullptr;
}
FrameAdmission submit_editor_picture(DeviceOwner &owner,std::uint64_t output,const freej_engine::CompositionLease &completed,
                                    bool download,unsigned slots,bool prefer_nv12) {
  if(!completed || completed->prepared_views.size()!=1 || !completed->views.empty())return {{},"editor-view"};
  auto data=prepared_editor_picture(completed);
  if(!data)return {{},"editor-stale"};
  return render_editor_preview(owner,output,*data,download,completed->prepared_views.front(),slots,prefer_nv12);
}
EditorPreviewSession::EditorPreviewSession(DeviceOwner &owner,std::uint64_t output):owner_(owner),output_(output),epoch_(owner.generation()) {
  if(!DeviceOwner::is_native_thread() || !output_)throw std::invalid_argument("invalid preview owner/output");
}
EditorPreviewSession::~EditorPreviewSession() {
  stop();
  if(owner_.state()==DeviceState::ready && owner_.generation()==epoch_)
    owner_.operate(epoch_,[&](auto*){owner_.resources(epoch_).detach(output_);});
}
void EditorPreviewSession::expect(const freej_engine::CompositionRequest &request) {
  if(!DeviceOwner::is_native_thread() || stopped_)throw std::logic_error("preview session stopped or wrong owner");
  if(!expected_ || *expected_!=request) {
    if(ticket_==UINT64_MAX)throw std::overflow_error("preview ticket exhausted");
    retired_admissions_.erase(std::remove_if(retired_admissions_.begin(),retired_admissions_.end(),[](const auto &admission){return admission.expired();}),retired_admissions_.end());
    if(!expected_admission_.expired())retired_admissions_.push_back(expected_admission_);
    expected_admission_.reset();++ticket_;expected_=request;
  }
}
bool EditorPreviewSession::current(const EditorPreviewOutput &output) const {
  return !stopped_ && expected_ && output.session==identity_ && output.ticket==ticket_ && output.request==*expected_ &&
      (output.pixels || (output.token && owner_.state()==DeviceState::ready && output.token.epoch==epoch_ && owner_.generation()==epoch_));
}
bool EditorPreviewSession::poll() {
  if(!DeviceOwner::is_native_thread() || owner_.state()!=DeviceState::ready || owner_.generation()!=epoch_)return false;
  return owner_.operate(epoch_,[&](auto*){owner_.resources(epoch_).poll();});
}
EditorPreviewOutput EditorPreviewSession::submit(const freej_engine::CompositionLease &completed,bool download) {
  reason_="editor-stale";
  if(!DeviceOwner::is_native_thread()){reason_="owner-unavailable";return {};}
  if(stopped_ || !completed || !expected_ || completed->request!=*expected_)return {};
  for(const auto &prior:retired_admissions_)if(prior.lock()==completed->identity)return {};
  if(auto admitted=expected_admission_.lock();admitted && admitted!=completed->identity)return {};
  expected_admission_=completed->identity;
  EditorPreviewOutput result;result.request=completed->request;result.ticket=ticket_;result.session=identity_;
  if(completed->prepared_views.empty()) {
    if(completed->views.size()!=1 || !completed->views[0]) {reason_="editor-view";return {};}
    result.pixels=completed->views[0];reason_="cpu";return result;
  }
  if(owner_.state()!=DeviceState::ready || owner_.generation()!=epoch_) {reason_="owner-unavailable";return {};}
  auto rendered=submit_editor_picture(owner_,output_,completed,download);reason_=rendered.reason;
  if(!rendered.token)return {};
  result.token=rendered.token;result.admission=completed->prepared_views.front();
  if(!current(result)){release(result);reason_="editor-stale";return {};}
  return result;
}
bool EditorPreviewSession::observe(const EditorPreviewOutput &output,std::vector<unsigned char> &bytes) {
  if(!DeviceOwner::is_native_thread() || !current(output))return false;
  if(output.pixels) {
    bytes.clear();for(auto word:output.pixels->pixels)for(int shift:{16,8,0,24})bytes.push_back(word>>shift);return true;
  }
  bool read=false;owner_.operate(epoch_,[&](auto*){read=owner_.resources(epoch_).read(output.token,bytes);});return read;
}
ResourcePool::Present EditorPreviewSession::present(const EditorPreviewOutput &output,SDL_Window *window) {
  if(!DeviceOwner::is_native_thread() || !current(output) || !output.token)return ResourcePool::Present::failed;
  auto result=ResourcePool::Present::failed;
  owner_.operate(epoch_,[&](auto*){result=owner_.resources(epoch_).present(output.token,window);});return result;
}
void EditorPreviewSession::release(EditorPreviewOutput &output) {
  if(!DeviceOwner::is_native_thread())throw std::logic_error("preview release requires native ownership");
  if(output.session && output.session!=identity_)return;
  if(output.session==identity_ && output.token && owner_.state()==DeviceState::ready && output.token.epoch==owner_.generation())
    owner_.operate(output.token.epoch,[&](auto*){owner_.resources(output.token.epoch).release(output.token);});
  output={};
}
}
