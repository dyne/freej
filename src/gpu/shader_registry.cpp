#include "shader_registry.h"
#include "embedded.h"
#include <cstring>

namespace freej::gpu {
namespace {
SDL_GPUShaderCreateInfo info(const unsigned char* bytes, size_t size,
                            SDL_GPUShaderStage stage, Uint32 samplers) {
    SDL_GPUShaderCreateInfo result{};
    result.code = bytes;
    result.code_size = size;
    result.entrypoint = "main";
    result.format = SDL_GPU_SHADERFORMAT_SPIRV;
    result.stage = stage;
    result.num_samplers = samplers;
    result.num_uniform_buffers = 1;
    return result;
}
Uint32 word(const Uint8* bytes, size_t index) {
    const auto* p = bytes + index * 4;
    return Uint32(p[0]) | (Uint32(p[1]) << 8) | (Uint32(p[2]) << 16) | (Uint32(p[3]) << 24);
}
}
std::span<const ShaderAsset> shader_assets() noexcept {
    static const ShaderAsset assets[] = {
        {"quad.vert", info(embedded::shader_0, sizeof(embedded::shader_0), SDL_GPU_SHADERSTAGE_VERTEX, 0)},
        {"texture.frag", info(embedded::shader_1, sizeof(embedded::shader_1), SDL_GPU_SHADERSTAGE_FRAGMENT, 1)},
        {"solid.frag", info(embedded::shader_2, sizeof(embedded::shader_2), SDL_GPU_SHADERSTAGE_FRAGMENT, 0)},
        {"placement.frag", info(embedded::shader_3, sizeof(embedded::shader_3), SDL_GPU_SHADERSTAGE_FRAGMENT, 2)},
        {"placement.vert", info(embedded::shader_4, sizeof(embedded::shader_4), SDL_GPU_SHADERSTAGE_VERTEX, 0)},
        {"present.frag", info(embedded::shader_5, sizeof(embedded::shader_5), SDL_GPU_SHADERSTAGE_FRAGMENT, 1)},
        {"transition.frag", info(embedded::shader_6, sizeof(embedded::shader_6), SDL_GPU_SHADERSTAGE_FRAGMENT, 3)},
        {"color.frag", info(embedded::shader_7, sizeof(embedded::shader_7), SDL_GPU_SHADERSTAGE_FRAGMENT, 1)},
        {"generate.frag", info(embedded::shader_8, sizeof(embedded::shader_8), SDL_GPU_SHADERSTAGE_FRAGMENT, 0)},
        {"blur.frag", info(embedded::shader_9, sizeof(embedded::shader_9), SDL_GPU_SHADERSTAGE_FRAGMENT, 1)},
        {"fusion.frag", info(embedded::shader_10, sizeof(embedded::shader_10), SDL_GPU_SHADERSTAGE_FRAGMENT, 1)},
        {"editor.frag", info(embedded::shader_11, sizeof(embedded::shader_11), SDL_GPU_SHADERSTAGE_FRAGMENT, 3)}
    };
    return assets;
}
bool shader_stage_valid(const SDL_GPUShaderCreateInfo& info) noexcept {
    if (!info.code || info.code_size < 20 || info.code_size % 4 ||
        info.format != SDL_GPU_SHADERFORMAT_SPIRV || !info.entrypoint ||
        std::strcmp(info.entrypoint, "main") || word(info.code, 0) != 0x07230203)
        return false;
    if (info.stage != SDL_GPU_SHADERSTAGE_VERTEX && info.stage != SDL_GPU_SHADERSTAGE_FRAGMENT)
        return false;
    const Uint32 model = info.stage == SDL_GPU_SHADERSTAGE_VERTEX ? 0 : 4;
    const size_t words = info.code_size / 4;
    unsigned entries = 0;
    for (size_t at = 5; at < words;) {
        const Uint32 instruction = word(info.code, at);
        const size_t count = instruction >> 16;
        if (!count || count > words - at) return false;
        if ((instruction & 0xffff) == 15) {
            if (count < 5 || word(info.code, at + 1) != model ||
                word(info.code, at + 3) != 0x6e69616d || word(info.code, at + 4) != 0)
                return false;
            ++entries;
        }
        at += count;
    }
    return entries == 1;
}
}
