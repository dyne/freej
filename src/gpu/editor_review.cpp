#include "editor_review.h"
#include "editor_preview.h"
#include "../editor/play_gpu.h"
#include "../editor/play_diagnostics.h"
#include <cstring>

namespace freej_gpu {
namespace {
class Review final : public freej_edit::ReviewGpu {
  DeviceOwner owner_;
  std::unique_ptr<EditorPreviewSession> session_;
  EditorPreviewOutput frame_;
  SDL_Window *window_;
  SDL_GPUTexture *ui_=nullptr;
  SDL_GPUTransferBuffer *transfer_=nullptr;
  unsigned width_=0,height_=0;
  std::vector<unsigned char> cached_;
  std::uint64_t presents_=0,ui_bytes_=0,preparations_=0;
  std::uint64_t ui_peak_bytes_=0,draws_=0;
  void clear_ui(SDL_GPUDevice *d) {
    if(ui_)SDL_ReleaseGPUTexture(d,ui_);
    if(transfer_)SDL_ReleaseGPUTransferBuffer(d,transfer_);
    ui_=nullptr;transfer_=nullptr;cached_.clear();width_=height_=0;
  }
public:
  Review(SDL_Window *window,Mode mode):window_(window) {
    auto observation=owner_.start(mode);
    if(owner_.state()!=DeviceState::ready || !owner_.claim_borrowed(owner_.generation(),window_))
      throw freej_edit::Error("unavailable_capability","/gpu",std::string("editor GPU ")+mode_name(mode)+" unavailable: "+observation.stage+" "+observation.error);
    owner_.operate(owner_.generation(),[&](auto*){
      if(!owner_.resources(owner_.generation()).bind_window(1,window_))throw std::runtime_error("review window binding");
    });
    session_=std::make_unique<EditorPreviewSession>(owner_,1);
    freej_edit::PlayDiagnostics::print("review_gpu driver=%s adapter=%s",observation.driver.c_str(),observation.device_name.c_str());
  }
  ~Review() {
    auto stats=owner_.resource_stats();
    freej_edit::PlayDiagnostics::print("review_gpu presents=%llu preparations=%llu ui_upload_bytes=%llu downloads=%llu",
        (unsigned long long)presents_,(unsigned long long)preparations_,(unsigned long long)ui_bytes_,(unsigned long long)stats.download_bytes);
    std::uint64_t uploaded=0;
    owner_.operate(owner_.generation(),[&](auto*){uploaded=owner_.resources(owner_.generation()).uploads().upload_bytes;});
    freej_edit::PlayDiagnostics::print("review_gpu draws=%llu pipeline_builds=%llu source_upload_bytes=%llu ui_peak_bytes=%llu canvas_peak_bytes=%llu",
        (unsigned long long)draws_,(unsigned long long)owner_.editor_pipeline_builds(),(unsigned long long)uploaded,
        (unsigned long long)ui_peak_bytes_,(unsigned long long)stats.peak_bytes);
    session_->release(frame_);session_.reset();
    owner_.operate(owner_.generation(),[&](auto *d){
      clear_ui(d);
      // Resource and upload destructors must never wait for review fences.
      // SDL defers destruction of resources still referenced by submitted work.
      owner_.resources(owner_.generation()).abandon();
    });
    owner_.release_borrowed(owner_.generation(),window_);
  }
  void expect(const freej_engine::CompositionRequest &r) override {session_->expect(r);}
  void poll() override {session_->poll();}
  Present prepare(const freej_engine::CompositionLease &frame) override {
    session_->release(frame_);session_->poll();
    frame_=session_->submit(frame);++preparations_;
    if(frame_.token && !frame->prepared_views.empty())
      draws_+=std::static_pointer_cast<const freej_edit::SequencePreview>(frame->prepared_views[0]->payload)->draws.size();
    if(frame_.token)return Present::submitted;
    const std::string reason=session_->reason();
    // A cached idle slot can keep an otherwise eligible resized canvas over
    // budget indefinitely. Materialize its prepared sources on CPU instead.
    return reason=="queue-full"?Present::deferred:Present::failed;
  }
  Present present(SDL_Surface *surface,const SDL_FRect &image) override {
    if(!session_->current(frame_) || !surface || surface->w>8192 || surface->h>8192)return Present::failed;
    auto result=Present::failed;
    owner_.operate(owner_.generation(),[&](auto *d){
      const unsigned w=surface->w,h=surface->h;
      const auto bytes=std::size_t(w)*h*4;
      if(bytes>64*1024*1024)return;
      // Separate UI ledger: CPU surface/cache plus GPU texture/transfer. Each
      // extent is admitted before allocation, with a 256 MiB aggregate cap.
      ui_peak_bytes_=std::max(ui_peak_bytes_,std::uint64_t(bytes)*4);
      if(width_!=w || height_!=h) {
        clear_ui(d);
        SDL_GPUTextureCreateInfo texture{};texture.type=SDL_GPU_TEXTURETYPE_2D;
        texture.format=SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;texture.usage=SDL_GPU_TEXTUREUSAGE_SAMPLER;
        texture.width=w;texture.height=h;texture.layer_count_or_depth=1;texture.num_levels=1;
        ui_=SDL_CreateGPUTexture(d,&texture);
        SDL_GPUTransferBufferCreateInfo upload{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,Uint32(bytes),0};
        transfer_=SDL_CreateGPUTransferBuffer(d,&upload);
        if(!ui_ || !transfer_)return;
        width_=w;height_=h;
      }
      // Cache the UI independently from the canvas. Upload only changed rows;
      // a hover or caret never uploads a decoded/composited picture.
      unsigned top=0,bottom=h;
      auto *pixels=static_cast<const unsigned char*>(surface->pixels);
      if(cached_.size()==bytes) {
        while(top<h && !std::memcmp(cached_.data()+std::size_t(top)*w*4,pixels+std::size_t(top)*surface->pitch,w*4))++top;
        while(bottom>top && !std::memcmp(cached_.data()+std::size_t(bottom-1)*w*4,pixels+std::size_t(bottom-1)*surface->pitch,w*4))--bottom;
      }
      if(top<bottom) {
        auto *mapped=static_cast<unsigned char*>(SDL_MapGPUTransferBuffer(d,transfer_,true));
        if(!mapped)return;
        for(unsigned row=top;row<bottom;++row)std::memcpy(mapped+std::size_t(row-top)*w*4,pixels+std::size_t(row)*surface->pitch,w*4);
        SDL_UnmapGPUTransferBuffer(d,transfer_);
        auto *command=SDL_AcquireGPUCommandBuffer(d);if(!command)return;
        auto *copy=SDL_BeginGPUCopyPass(command);if(!copy){SDL_CancelGPUCommandBuffer(command);return;}
        const SDL_GPUTextureTransferInfo source{transfer_,0,w,bottom-top};
        const SDL_GPUTextureRegion target{ui_,0,0,0,top,0,w,bottom-top,1};
        SDL_UploadToGPUTexture(copy,&source,&target,false);SDL_EndGPUCopyPass(copy);
        if(!SDL_SubmitGPUCommandBuffer(command))return;
        cached_.resize(bytes);
        for(unsigned row=0;row<h;++row)std::memcpy(cached_.data()+std::size_t(row)*w*4,pixels+std::size_t(row)*surface->pitch,w*4);
        ui_bytes_+=std::uint64_t(w)*(bottom-top)*4;
      }
      ResourcePool::ReviewLayer layer{image,ui_};
      const auto native=owner_.resources(owner_.generation()).present(frame_.token,window_,&layer);
      if(native==ResourcePool::Present::submitted){++presents_;result=Present::submitted;}
      else if(native==ResourcePool::Present::deferred)result=Present::deferred;
    });
    return result;
  }
};
std::unique_ptr<freej_edit::ReviewGpu> create(SDL_Window *window,const std::string &mode) {
  // Keep the backend entry safe independently of the editor's factory gate.
  if(mode=="auto") {freej_edit::PlayDiagnostics::print("review_gpu fallback=qualification-unknown");return {};}
  return std::make_unique<Review>(window,parse_mode(mode.c_str()));
}
}
void install_editor_review(){freej_edit::review_gpu_factory=create;}
}
