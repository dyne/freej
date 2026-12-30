#include "picture_operation.h"
#include "spatial_gpu.h"
#include "shader_registry.h"
#include "picture_render.h"
#include <algorithm>
#include <stdexcept>
namespace freej_gpu {
class SpatialRenderer {
  enum Mode : unsigned { checker, blur, solid };
  SDL_GPUDevice *device;
  SDL_GPUShader *vertex=nullptr;
  std::array<SDL_GPUShader*,3> fragment{};
  std::array<SDL_GPUGraphicsPipeline*,3> pipeline{};
  SDL_GPUSampler *sampler=nullptr;
  void clear() {
    if(sampler)SDL_ReleaseGPUSampler(device,sampler);
    for(auto *p:pipeline)if(p)SDL_ReleaseGPUGraphicsPipeline(device,p);
    for(auto *f:fragment)if(f)SDL_ReleaseGPUShader(device,f);
    if(vertex)SDL_ReleaseGPUShader(device,vertex);
  }
  static void check(bool ok){if(!ok)throw std::runtime_error(SDL_GetError());}
public:
  static constexpr std::array<unsigned,3> fragment_assets{8,9,2};
  SpatialRenderer(const SpatialRenderer&)=delete;
  SpatialRenderer &operator=(const SpatialRenderer&)=delete;
  explicit SpatialRenderer(SDL_GPUDevice *gpu):device(gpu) {
    try {
      auto assets=freej::gpu::shader_assets();
      vertex=SDL_CreateGPUShader(device,&assets[4].info);check(vertex);
      for(unsigned i=0;i<fragment_assets.size();++i) {
        fragment[i]=SDL_CreateGPUShader(device,&assets[fragment_assets[i]].info);check(fragment[i]);
        SDL_GPUGraphicsPipelineCreateInfo info{};info.vertex_shader=vertex;info.fragment_shader=fragment[i];
        info.primitive_type=SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
        SDL_GPUColorTargetDescription color{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,{}};
        info.target_info={&color,1,SDL_GPU_TEXTUREFORMAT_INVALID,false};pipeline[i]=SDL_CreateGPUGraphicsPipeline(device,&info);check(pipeline[i]);
      }
      SDL_GPUSamplerCreateInfo sample{};sample.address_mode_u=sample.address_mode_v=sample.address_mode_w=SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
      sampler=SDL_CreateGPUSampler(device,&sample);check(sampler);
    }catch(...){clear();throw;}
  }
  ~SpatialRenderer(){clear();}
  void draw(SDL_GPUCommandBuffer *command,SDL_GPUTexture *target,SDL_GPUTexture *source,Mode mode,const void *uniform,
            unsigned size,SpatialStats &recorded,SDL_GPUTexture *auxiliary=nullptr) {
    if(!target || (mode==blur && (!source || target==source || target==auxiliary)))throw std::runtime_error("spatial feedback");
    SDL_GPUColorTargetInfo color{};color.texture=target;color.load_op=SDL_GPU_LOADOP_DONT_CARE;color.store_op=SDL_GPU_STOREOP_STORE;
    auto *pass=SDL_BeginGPURenderPass(command,&color,1,nullptr);check(pass);
    SDL_BindGPUGraphicsPipeline(pass,pipeline[mode]);const float vertexUniform[]={2,-2,-1,1};
    SDL_PushGPUVertexUniformData(command,0,vertexUniform,sizeof(vertexUniform));
    SDL_PushGPUFragmentUniformData(command,0,uniform,size);
    if(mode==blur) {
      const SDL_GPUTextureSamplerBinding bindings[]={{source,sampler},{auxiliary?auxiliary:source,sampler}};
      SDL_BindGPUFragmentSamplers(pass,0,bindings,2);
    }
    SDL_DrawGPUPrimitives(pass,6,1,0,0);++recorded.draws;
    if(mode!=blur)++recorded.generations;
    SDL_EndGPURenderPass(pass);
  }
  void encode(SDL_GPUCommandBuffer *command,SDL_GPUTexture *target,SDL_GPUTexture *scratch,const SpatialPlan &plan,const std::vector<SDL_GPUTexture*> &sources,SpatialStats &recorded) {
    const bool generated=plan.input.generates();
    if(sources.size()!=(generated?0:1) || (plan.needs_scratch() && (!scratch || target==scratch)))throw std::runtime_error("spatial bindings");
    SDL_GPUTexture *source=generated?target:sources[0];
    if(plan.input.source==freej_ops::Operation::solid) {
      const auto rgba=plan.input.value;
      const float uniform[]={float(rgba>>24)/255, float((rgba>>16)&255)/255,
                             float((rgba>>8)&255)/255, float(rgba&255)/255};
      draw(command,target,nullptr,solid,uniform,sizeof(uniform),recorded);
    } else if(generated) {
      const std::uint32_t uniform[]={plan.phase,plan.input.value,0,0};
      draw(command,target,nullptr,checker,uniform,sizeof(uniform),recorded);
    }
    if(!plan.input.radius && generated)return;
    int uniform[16]={0,int(plan.input.radius),int(plan.width),int(plan.height)};
    if(plan.input.filter!=freej_ops::Operation{}) {
      uniform[0]=plan.input.filter==freej_ops::Operation::invert?5:6;
      draw(command,target,source,blur,uniform,sizeof(uniform),recorded);
      return;
    }
    if(plan.input.glow && plan.input.glow->gain) {
      if(!source || source==target || source==scratch)throw std::runtime_error("glow feedback");
      const auto &glow=*plan.input.glow;
      uniform[0]=3;uniform[4]=int(glow.threshold);uniform[5]=int(glow.spread);
      draw(command,scratch,source,blur,uniform,sizeof(uniform),recorded);
      if(glow.radius) {
        uniform[0]=0;uniform[1]=int(glow.radius);
        std::copy(plan.weights.begin(),plan.weights.end(),uniform+4);
        draw(command,target,scratch,blur,uniform,sizeof(uniform),recorded);uniform[0]=1;
        draw(command,scratch,target,blur,uniform,sizeof(uniform),recorded);
      }
      uniform[0]=4;uniform[4]=int(glow.gain);
      uniform[5]=int(glow.color>>16);uniform[6]=int((glow.color>>8)&255);uniform[7]=int(glow.color&255);
      draw(command,target,source,blur,uniform,sizeof(uniform),recorded,scratch);
      return;
    }
    if(plan.input.convolution) {
      uniform[0]=2;
      const auto &kernel=*plan.input.convolution;
      std::copy(kernel.weights.begin(),kernel.weights.end(),uniform+4);
      uniform[13]=kernel.bias;
      draw(command,target,source,blur,uniform,sizeof(uniform),recorded);
      return;
    }
    std::copy(plan.weights.begin(),plan.weights.end(),uniform+4);
    if(plan.input.radius) {
      draw(command,scratch,source,blur,uniform,sizeof(uniform),recorded);uniform[0]=1;
      draw(command,target,scratch,blur,uniform,sizeof(uniform),recorded);
    } else draw(command,target,source,blur,uniform,sizeof(uniform),recorded);
  }
};
bool encode_picture_spatial(DeviceOwner &owner,FrameToken token,const SpatialPlan &plan,const std::vector<GraphTextureInput> &inputs) {
  bool submitted=false;
  picture_operation(owner,token.epoch,[&](auto *device) {
    if(!owner.spatial_renderer_){owner.spatial_renderer_=std::make_shared<SpatialRenderer>(device);owner.spatial_stats_.pipeline_builds+=SpatialRenderer::fragment_assets.size();}
    SpatialStats recorded;
    submitted=owner.resources(token.epoch).submit_graph(token,inputs,[&](auto *command,auto *target,auto *scratch,const auto &textures){
      owner.spatial_renderer_->encode(command,target,scratch,plan,textures,recorded);
    });
    if(submitted){owner.spatial_stats_.draws+=recorded.draws;owner.spatial_stats_.generations+=recorded.generations;}
  });return submitted;
}
FrameAdmission render_spatial(DeviceOwner &owner,std::uint64_t output,const SpatialInput &input,bool download) {
  const auto plan=plan_spatial(input);if(!plan)return {{},plan.reason};
  if(!FREEJ_NATIVE_GPU_EFFECTS)return {{},"gpu-effects-disabled"};
  if(!output)return {{},"invalid-target"};
  if(!DeviceOwner::is_native_thread() || owner.state()!=DeviceState::ready)return {{},"owner-unavailable"};
  const auto epoch=owner.generation();FrameAdmission result{{},"owner-unavailable"};
  owner.operate(epoch,[&](auto *device) {
    std::vector<FrozenDraw> sources;
    if(!input.generates()){FrozenDraw draw;draw.frame=input.frame;draw.image={input.frame->source_incarnation,epoch,input.frame->generation,input.frame->layout};sources.push_back(std::move(draw));}
    auto &pool=owner.resources(epoch);result=pool.begin(output,plan.width,plan.height,download,sources,plan.needs_scratch());
    if(!result.token)return;
    try {
      if(!owner.spatial_renderer_) {owner.spatial_renderer_=std::make_shared<SpatialRenderer>(device);owner.spatial_stats_.pipeline_builds+=SpatialRenderer::fragment_assets.size();}
      auto renderer=owner.spatial_renderer_;
      SpatialStats recorded;
      const auto encode=[&](SDL_GPUCommandBuffer *command,SDL_GPUTexture *target,SDL_GPUTexture *scratch,const auto &textures){renderer->encode(command,target,scratch,plan,textures,recorded);};
      const bool submitted=plan.needs_scratch()?pool.submit_composite(result.token,encode):pool.submit(result.token,[&](auto *command,auto *target,const auto &textures){encode(command,target,nullptr,textures);});
      if(!submitted){pool.cancel(result.token);result={{},"spatial-submit"};}
      else {owner.spatial_stats_.draws+=recorded.draws;owner.spatial_stats_.generations+=recorded.generations;}
    }catch(...){pool.cancel(result.token);throw;}
  });return result;
}
}
