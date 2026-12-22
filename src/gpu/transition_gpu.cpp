#include "picture_operation.h"
#include "transition_gpu.h"
#include "shader_registry.h"
#include "picture_render.h"
#include <stdexcept>
namespace freej_gpu {
class TransitionRenderer {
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
  TransitionRenderer(const TransitionRenderer&)=delete;
  TransitionRenderer &operator=(const TransitionRenderer&)=delete;
  explicit TransitionRenderer(SDL_GPUDevice *gpu):device(gpu) {
    try {
      auto assets=freej::gpu::shader_assets();
      vertex=SDL_CreateGPUShader(device,&assets[4].info);check(vertex);
      fragment=SDL_CreateGPUShader(device,&assets[6].info);check(fragment);
      SDL_GPUGraphicsPipelineCreateInfo info{};info.vertex_shader=vertex;info.fragment_shader=fragment;
      info.primitive_type=SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
      SDL_GPUColorTargetDescription color{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,{}};
      info.target_info={&color,1,SDL_GPU_TEXTUREFORMAT_INVALID,false};pipeline=SDL_CreateGPUGraphicsPipeline(device,&info);check(pipeline);
      SDL_GPUSamplerCreateInfo sample{};sample.address_mode_u=sample.address_mode_v=sample.address_mode_w=SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
      sampler=SDL_CreateGPUSampler(device,&sample);check(sampler);
    }catch(...){clear();throw;}
  }
  ~TransitionRenderer(){clear();}
  void encode(SDL_GPUCommandBuffer *command,SDL_GPUTexture *target,const TransitionPlan &plan,const std::vector<SDL_GPUTexture*> &sources) {
    const unsigned expected=plan.input.kind==Transition::luma_matte?3:2;
    if(!plan || sources.size()!=expected)throw std::runtime_error("transition bindings");
    for(auto *source:sources)if(!source || source==target)throw std::runtime_error("transition feedback");
    SDL_GPUColorTargetInfo color{};color.texture=target;color.load_op=SDL_GPU_LOADOP_DONT_CARE;color.store_op=SDL_GPU_STOREOP_STORE;
    auto *pass=SDL_BeginGPURenderPass(command,&color,1,nullptr);check(pass);
    SDL_BindGPUGraphicsPipeline(pass,pipeline);
    const float vertexUniform[]={2,-2,-1,1};const int fragmentUniform[]={int(plan.input.kind),int(plan.progress),int(plan.width),int(plan.height)};
    SDL_PushGPUVertexUniformData(command,0,vertexUniform,sizeof(vertexUniform));
    SDL_PushGPUFragmentUniformData(command,0,fragmentUniform,sizeof(fragmentUniform));
    const SDL_GPUTextureSamplerBinding bindings[]={{sources[0],sampler},{sources[1],sampler},{sources[expected==3?2:0],sampler}};
    SDL_BindGPUFragmentSamplers(pass,0,bindings,3);SDL_DrawGPUPrimitives(pass,6,1,0,0);SDL_EndGPURenderPass(pass);
  }
};
bool encode_picture_transition(DeviceOwner &owner,FrameToken token,const TransitionPlan &plan,const std::vector<GraphTextureInput> &inputs) {
  bool submitted=false;
  picture_operation(owner,token.epoch,[&](auto *device) {
    if(!owner.transition_renderer_){owner.transition_renderer_=std::make_shared<TransitionRenderer>(device);++owner.transition_pipeline_builds_;}
    submitted=owner.resources(token.epoch).submit_graph(token,inputs,[&](auto *command,auto *target,auto*,const auto &textures){
      owner.transition_renderer_->encode(command,target,plan,textures);
    });
  });return submitted;
}
FrameAdmission render_transition(DeviceOwner &owner,std::uint64_t output,const TransitionInput &input,bool download) {
  const auto plan=plan_transition(input);if(!plan)return {{},plan.reason};
  if(!output)return {{},"invalid-target"};
  if(!DeviceOwner::is_native_thread() || owner.state()!=DeviceState::ready)return {{},"owner-unavailable"};
  const auto epoch=owner.generation();FrameAdmission result{{},"owner-unavailable"};
  owner.operate(epoch,[&](auto *device) {
    std::vector<FrozenDraw> sources;
    for(const auto &frame:{input.first,input.second,input.kind==Transition::luma_matte?input.matte:freej_engine::FrameLease{}}) {
      if(!frame)continue;
      FrozenDraw draw;draw.frame=frame;draw.image={frame->source_incarnation,epoch,frame->generation,frame->layout};sources.push_back(std::move(draw));
    }
    auto &pool=owner.resources(epoch);result=pool.begin(output,plan.width,plan.height,download,sources);
    if(!result.token)return;
    try {
      if(!owner.transition_renderer_) {
        owner.transition_renderer_=std::make_shared<TransitionRenderer>(device);++owner.transition_pipeline_builds_;
      }
      auto renderer=owner.transition_renderer_;
      if(!pool.submit(result.token,[&](auto *command,auto *target,const auto &textures){renderer->encode(command,target,plan,textures);})) {
        pool.cancel(result.token);result={{},"transition-submit"};
      }
    }catch(...){pool.cancel(result.token);throw;}
  });return result;
}
}
