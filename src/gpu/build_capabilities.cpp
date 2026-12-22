#include <SDL3/SDL_gpu.h>

namespace freej::gpu {
// Build metadata only; runtime discovery belongs to the native SDL owner.
SDL_GPUShaderFormat compiled_shader_formats() noexcept {
    return FREEJ_GPU_VULKAN ? SDL_GPU_SHADERFORMAT_SPIRV : SDL_GPU_SHADERFORMAT_INVALID;
}
bool compiled_effects() noexcept { return FREEJ_GPU_EFFECTS; }
}
