#include "picture_operation.h"
#include "color_gpu.h"
#include "shader_registry.h"
#include "picture_render.h"
#include <stdexcept>
namespace freej_gpu {
class ColorRenderer {
  SDL_GPUDevice *device;
  SDL_GPUShader *vertex=nullptr,*fragment=nullptr;
  SDL_GPUGraphicsPipeline *pipeline=nullptr;
  SDL_GPUSampler *sampler=nullptr;
  void clear() {
    if(sampler)SDL_ReleaseGPUSampler(device,sampler);
    if(pipeline)SDL_ReleaseGPUGraphicsPipeline(device,pipeline);
    if(fragment)SDL_ReleaseGPUShader(device,fragment);
    if(vertex)SDL_ReleaseGPUShader(device,vertex);
  }
  static void check(bool ok){if(!ok)throw std::runtime_error(SDL_GetError());}
public:
  ColorRenderer(const ColorRenderer&)=delete;
  ColorRenderer &operator=(const ColorRenderer&)=delete;
  explicit ColorRenderer(SDL_GPUDevice *gpu):device(gpu) {
    try {
      auto assets=freej::gpu::shader_assets();
      vertex=SDL_CreateGPUShader(device,&assets[4].info);check(vertex);
      fragment=SDL_CreateGPUShader(device,&assets[7].info);check(fragment);
      SDL_GPUGraphicsPipelineCreateInfo info{};info.vertex_shader=vertex;info.fragment_shader=fragment;
      info.primitive_type=SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
      SDL_GPUColorTargetDescription color{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,{}};
      info.target_info={&color,1,SDL_GPU_TEXTUREFORMAT_INVALID,false};pipeline=SDL_CreateGPUGraphicsPipeline(device,&info);check(pipeline);
      SDL_GPUSamplerCreateInfo sample{};sample.address_mode_u=sample.address_mode_v=sample.address_mode_w=SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
      sampler=SDL_CreateGPUSampler(device,&sample);check(sampler);
    }catch(...){clear();throw;}
  }
  ~ColorRenderer(){clear();}
  void encode(SDL_GPUCommandBuffer *command,SDL_GPUTexture *target,const ColorPlan &plan,const std::vector<SDL_GPUTexture*> &sources) {
    if(!plan || sources.size()!=1 || !sources[0] || sources[0]==target)throw std::runtime_error("color bindings");
    SDL_GPUColorTargetInfo color{};color.texture=target;color.load_op=SDL_GPU_LOADOP_DONT_CARE;color.store_op=SDL_GPU_STOREOP_STORE;
    auto *pass=SDL_BeginGPURenderPass(command,&color,1,nullptr);check(pass);
    SDL_BindGPUGraphicsPipeline(pass,pipeline);
    const float vertexUniform[]={2,-2,-1,1};
    SDL_PushGPUVertexUniformData(command,0,vertexUniform,sizeof(vertexUniform));
    SDL_PushGPUFragmentUniformData(command,0,plan.uniform.data(),sizeof(plan.uniform));
    const SDL_GPUTextureSamplerBinding binding{sources[0],sampler};
    SDL_BindGPUFragmentSamplers(pass,0,&binding,1);SDL_DrawGPUPrimitives(pass,6,1,0,0);SDL_EndGPURenderPass(pass);
  }
};
bool encode_picture_color(DeviceOwner &owner,FrameToken token,const ColorPlan &plan,const std::vector<GraphTextureInput> &inputs) {
  bool submitted=false;
  picture_operation(owner,token.epoch,[&](auto *device) {
    if(!owner.color_renderer_){owner.color_renderer_=std::make_shared<ColorRenderer>(device);++owner.color_pipeline_builds_;}
    submitted=owner.resources(token.epoch).submit_graph(token,inputs,[&](auto *command,auto *target,auto*,const auto &textures){
      owner.color_renderer_->encode(command,target,plan,textures);
    });
  });return submitted;
}
FrameAdmission render_color(DeviceOwner &owner,std::uint64_t output,const ColorInput &input,bool download) {
  const auto plan=plan_color(input);if(!plan)return {{},plan.reason};
  if(!FREEJ_NATIVE_GPU_EFFECTS)return {{},"gpu-effects-disabled"};
  if(!output)return {{},"invalid-target"};
  if(!DeviceOwner::is_native_thread() || owner.state()!=DeviceState::ready)return {{},"owner-unavailable"};
  const auto epoch=owner.generation();FrameAdmission result{{},"owner-unavailable"};
  owner.operate(epoch,[&](auto *device) {
    FrozenDraw draw;draw.frame=input.frame;draw.image={input.frame->source_incarnation,epoch,input.frame->generation,input.frame->layout};
    auto &pool=owner.resources(epoch);result=pool.begin(output,plan.width,plan.height,download,{draw});
    if(!result.token)return;
    try {
      if(!owner.color_renderer_) {
        owner.color_renderer_=std::make_shared<ColorRenderer>(device);++owner.color_pipeline_builds_;
      }
      auto renderer=owner.color_renderer_;
      if(!pool.submit(result.token,[&](auto *command,auto *target,const auto &textures){renderer->encode(command,target,plan,textures);})) {
        pool.cancel(result.token);result={{},"color-submit"};
      }
    }catch(...){pool.cancel(result.token);throw;}
  });return result;
}
}
