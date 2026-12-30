#include "fusion_gpu.h"
#include "picture_operation.h"
#include "shader_registry.h"
#include <algorithm>
#include <cstring>
#include <stdexcept>
namespace freej_gpu {
class FusionRenderer {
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
  FusionRenderer(const FusionRenderer&)=delete;
  FusionRenderer &operator=(const FusionRenderer&)=delete;
  explicit FusionRenderer(SDL_GPUDevice *gpu):device(gpu) {
    try {
      auto assets=freej::gpu::shader_assets();vertex=SDL_CreateGPUShader(device,&assets[4].info);check(vertex);
      fragment=SDL_CreateGPUShader(device,&assets[10].info);check(fragment);
      SDL_GPUGraphicsPipelineCreateInfo info{};info.vertex_shader=vertex;info.fragment_shader=fragment;
      info.primitive_type=SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
      SDL_GPUColorTargetDescription color{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,{}};
      info.target_info={&color,1,SDL_GPU_TEXTUREFORMAT_INVALID,false};pipeline=SDL_CreateGPUGraphicsPipeline(device,&info);check(pipeline);
      SDL_GPUSamplerCreateInfo sample{};sample.address_mode_u=sample.address_mode_v=sample.address_mode_w=SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
      sampler=SDL_CreateGPUSampler(device,&sample);check(sampler);
    }catch(...){clear();throw;}
  }
  ~FusionRenderer(){clear();}
  void draw(SDL_GPUCommandBuffer *command,SDL_GPUTexture *target,SDL_GPUTexture *source,const std::vector<ColorPlan> &plans,std::size_t first,std::size_t count,FusionStats &recorded) {
    if(!source || source==target || !count || count>color_run_limit)throw std::runtime_error("fusion bindings");
    int uniform[4+8*color_run_limit]={int(count),0,0,0};
    for(std::size_t i=0;i<count;++i)std::copy(plans[first+i].uniform.begin(),plans[first+i].uniform.end(),uniform+4+i*8);
    SDL_GPUColorTargetInfo color{};color.texture=target;color.load_op=SDL_GPU_LOADOP_DONT_CARE;color.store_op=SDL_GPU_STOREOP_STORE;
    auto *pass=SDL_BeginGPURenderPass(command,&color,1,nullptr);check(pass);
    SDL_BindGPUGraphicsPipeline(pass,pipeline);const float vertexUniform[]={2,-2,-1,1};
    SDL_PushGPUVertexUniformData(command,0,vertexUniform,sizeof(vertexUniform));SDL_PushGPUFragmentUniformData(command,0,uniform,sizeof(uniform));
    const SDL_GPUTextureSamplerBinding binding{source,sampler};SDL_BindGPUFragmentSamplers(pass,0,&binding,1);
    SDL_DrawGPUPrimitives(pass,6,1,0,0);++recorded.draws;SDL_EndGPURenderPass(pass);
  }
  void encode(SDL_GPUCommandBuffer *command,SDL_GPUTexture *target,SDL_GPUTexture *scratch,const std::vector<SDL_GPUTexture*> &sources,const std::vector<ColorPlan> &plans,bool fuse,FusionStats &recorded) {
    if(sources.size()!=1)throw std::runtime_error("fusion sources");
    auto *source=sources[0];
    if(fuse){draw(command,target,source,plans,0,plans.size(),recorded);return;}
    for(std::size_t i=0;i<plans.size();++i) {
      auto *next=(plans.size()-i)%2?target:scratch;
      if(!next)throw std::runtime_error("fusion scratch");
      draw(command,next,source,plans,i,1,recorded);source=next;
    }
  }
};
bool encode_picture_color_run(DeviceOwner &owner,FrameToken token,const std::vector<ColorPlan> &plans,const std::vector<GraphTextureInput> &inputs) {
  bool submitted=false;
  picture_operation(owner,token.epoch,[&](auto *device) {
    if(!owner.fusion_renderer_){owner.fusion_renderer_=std::make_shared<FusionRenderer>(device);++owner.fusion_stats_.pipeline_builds;}
    FusionStats recorded;
    submitted=owner.resources(token.epoch).submit_graph(token,inputs,[&](auto *command,auto *target,auto*,const auto &textures){
      owner.fusion_renderer_->encode(command,target,nullptr,textures,plans,true,recorded);
    });
    if(submitted)owner.fusion_stats_.draws+=recorded.draws;
  });
  return submitted;
}
FrameAdmission render_color_run(DeviceOwner &owner,std::uint64_t output,const freej_engine::FrameLease &frame,const std::vector<ColorInput> &colors,bool fuse,bool download) {
  if(colors.empty() || colors.size()>color_run_limit)return {{},"fusion-limit"};
  std::vector<ColorPlan> plans;
  for(auto color:colors) {
    if(color.frame)return {{},"fusion-source"};
    color.frame=frame;auto plan=plan_color(color);if(!plan)return {{},plan.reason};
    if(colors.size()>1 && !color_run_eligible(color.kind))return {{},"fusion-alpha"};
    plans.push_back(std::move(plan));
  }
  if(!FREEJ_NATIVE_GPU_EFFECTS)return {{},"gpu-effects-disabled"};
  if(!output)return {{},"invalid-target"};
  if(!DeviceOwner::is_native_thread() || owner.state()!=DeviceState::ready)return {{},"owner-unavailable"};
  const auto epoch=owner.generation();FrameAdmission result{{},"owner-unavailable"};
  owner.operate(epoch,[&](auto *device) {
    FrozenDraw draw;draw.frame=frame;draw.image={frame->source_incarnation,epoch,frame->generation,frame->layout};
    auto &pool=owner.resources(epoch);const bool scratch=!fuse && colors.size()>1;
    result=pool.begin(output,plans[0].width,plans[0].height,download,{draw},scratch);if(!result.token)return;
    try {
      if(!owner.fusion_renderer_){owner.fusion_renderer_=std::make_shared<FusionRenderer>(device);++owner.fusion_stats_.pipeline_builds;}
      auto renderer=owner.fusion_renderer_;FusionStats recorded;
      const auto encode=[&](SDL_GPUCommandBuffer *command,SDL_GPUTexture *target,SDL_GPUTexture *temp,const auto &sources){renderer->encode(command,target,temp,sources,plans,fuse,recorded);};
      const bool submitted=scratch?pool.submit_composite(result.token,encode):pool.submit(result.token,[&](auto *command,auto *target,const auto &sources){encode(command,target,nullptr,sources);});
      if(!submitted){pool.cancel(result.token);result={{},"fusion-submit"};}
      else owner.fusion_stats_.draws+=recorded.draws;
    }catch(...){pool.cancel(result.token);throw;}
  });return result;
}
ChainResult chain_gpu(DeviceOwner &owner,std::uint64_t output,const ChainInput &input) {
  // A CPU-returning chain is an explicit observation. A disabled owner selects
  // the complete CPU evaluation before any stateful callback or GPU admission.
  const auto plan=plan_chain(input);if(!plan){ChainResult result;result.reason=plan.reason;return result;}
  if(!output){ChainResult result;result.reason="invalid-target";return result;}
  if(!FREEJ_NATIVE_GPU_EFFECTS)return chain_scalar(input);
  if(!DeviceOwner::is_native_thread() || owner.state()!=DeviceState::ready){ChainResult result;result.reason="owner-unavailable";return result;}
  const char *failure="none";
  auto result=evaluate_chain(input,[&](const auto &frame,const auto &colors,bool fuse) {
    auto a=render_color_run(owner,output,frame,colors,fuse,true);if(!a.token){failure=a.reason;return freej_engine::FrameLease{};}
    std::vector<unsigned char> bytes;bool ok=false;
    const bool operated=owner.operate(a.token.epoch,[&](auto*){auto &pool=owner.resources(a.token.epoch);ok=pool.materialize(a.token,bytes);pool.release(a.token);});
    if(!ok){failure=operated?"fusion-materialize":"owner-unavailable";return freej_engine::FrameLease{};}
    std::vector<std::uint32_t> pixels(bytes.size()/4);
    for(std::size_t i=0;i<pixels.size();++i)pixels[i]=(std::uint32_t(bytes[i*4+3])<<24)|(std::uint32_t(bytes[i*4])<<16)|(std::uint32_t(bytes[i*4+1])<<8)|bytes[i*4+2];
    return chain_frame(frame,pixels);
  });
  if(!result && std::strcmp(failure,"none"))result.reason=failure;
  return result;
}
}
