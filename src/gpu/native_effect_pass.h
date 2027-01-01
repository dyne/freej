#pragma once
#include "engine/portable_operations.h"
#include <SDL3/SDL_gpu.h>
#include <span>
#include <stdexcept>

namespace freej_gpu {
inline std::array<int,16> gaussian_uniform(unsigned width,unsigned height,unsigned radius,bool vertical) {
  std::array<int,16> uniform{int(vertical),int(radius),int(width),int(height)};
  const auto &weights=freej_ops::gaussian_weights[radius];
  std::copy(weights.begin(),weights.end(),uniform.begin()+4);
  return uniform;
}

inline void draw_effect_pass(SDL_GPUCommandBuffer *command,SDL_GPUGraphicsPipeline *pipeline,
    SDL_GPUTexture *target,const void *uniform,unsigned size,std::span<const SDL_GPUTextureSamplerBinding> bindings) {
  SDL_GPUColorTargetInfo color{};
  color.texture=target;
  color.load_op=SDL_GPU_LOADOP_DONT_CARE;
  color.store_op=SDL_GPU_STOREOP_STORE;
  auto *pass=SDL_BeginGPURenderPass(command,&color,1,nullptr);
  if(!pass)throw std::runtime_error(SDL_GetError());
  SDL_BindGPUGraphicsPipeline(pass,pipeline);
  constexpr float transform[]={2,-2,-1,1};
  SDL_PushGPUVertexUniformData(command,0,transform,sizeof(transform));
  SDL_PushGPUFragmentUniformData(command,0,uniform,size);
  if(!bindings.empty())SDL_BindGPUFragmentSamplers(pass,0,bindings.data(),unsigned(bindings.size()));
  SDL_DrawGPUPrimitives(pass,6,1,0,0);
  SDL_EndGPURenderPass(pass);
}
}
