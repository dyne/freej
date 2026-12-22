#pragma once
#include <SDL3/SDL_gpu.h>
#include <span>

namespace freej::gpu {
struct ShaderAsset {
    const char* name;
    SDL_GPUShaderCreateInfo info;
};
// Borrowed immutable embedded storage, valid for the process lifetime.
std::span<const ShaderAsset> shader_assets() noexcept;
bool shader_stage_valid(const SDL_GPUShaderCreateInfo& info) noexcept;
}
