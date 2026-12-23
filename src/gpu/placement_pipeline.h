#pragma once
#include <SDL3/SDL_gpu.h>

namespace freej::gpu {
// Shared by the production placement renderer and the isolated platform probe.
// SDL copies these create parameters during this call; no borrowed state escapes.
inline SDL_GPUGraphicsPipeline* create_placement_pipeline(SDL_GPUDevice* device,
        SDL_GPUShader* vertex, SDL_GPUShader* fragment) {
    SDL_GPUColorTargetDescription color{};
    color.format=SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    SDL_GPUGraphicsPipelineCreateInfo info{};
    info.vertex_shader=vertex;
    info.fragment_shader=fragment;
    info.primitive_type=SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    info.target_info.color_target_descriptions=&color;
    info.target_info.num_color_targets=1;
    info.target_info.depth_stencil_format=SDL_GPU_TEXTUREFORMAT_INVALID;
    info.target_info.has_depth_stencil_target=false;
    return SDL_CreateGPUGraphicsPipeline(device,&info);
}
}
