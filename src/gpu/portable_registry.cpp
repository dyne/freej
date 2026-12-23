#include "portable_registry.h"
#include "portable_embedded.h"
#include <cstring>

namespace freej::gpu {
SDL_GPUShaderFormat fixture_format(std::string_view driver) noexcept {
    if(driver=="vulkan")return SDL_GPU_SHADERFORMAT_SPIRV;
    if(driver=="metal")return SDL_GPU_SHADERFORMAT_MSL;
    if(driver=="direct3d12")return SDL_GPU_SHADERFORMAT_DXIL;
    return SDL_GPU_SHADERFORMAT_INVALID;
}
std::span<const ShaderAsset> portable_shader_assets(SDL_GPUShaderFormat format) noexcept {
    if(format==SDL_GPU_SHADERFORMAT_SPIRV)return shader_assets();
    if(format==SDL_GPU_SHADERFORMAT_MSL)return portable_embedded::msl;
    if(format==SDL_GPU_SHADERFORMAT_DXIL)return portable_embedded::dxil;
    return {};
}
bool placement_shader_pair_valid(const ShaderAsset& vertex,const ShaderAsset& fragment) noexcept {
    if(!vertex.name || !fragment.name || std::strcmp(vertex.name,"placement.vert") ||
       std::strcmp(fragment.name,"placement.frag"))return false;
    const auto format=vertex.info.format;
    if(format!=SDL_GPU_SHADERFORMAT_SPIRV && format!=SDL_GPU_SHADERFORMAT_MSL && format!=SDL_GPU_SHADERFORMAT_DXIL)return false;
    const auto canonical=portable_shader_assets(format);
    if(canonical.size()!=12 || vertex.info.code!=canonical[4].info.code ||
       vertex.info.code_size!=canonical[4].info.code_size ||
       fragment.info.code!=canonical[3].info.code || fragment.info.code_size!=canonical[3].info.code_size)return false;
    for(const auto* asset:{&vertex,&fragment}) {
        const auto& info=asset->info;
        if(!info.code || !info.code_size || !info.entrypoint || info.format!=format ||
           std::strcmp(info.entrypoint,format==SDL_GPU_SHADERFORMAT_MSL?"main0":"main") ||
           info.num_uniform_buffers!=1 || info.num_storage_buffers || info.num_storage_textures || info.props)return false;
        if(format==SDL_GPU_SHADERFORMAT_SPIRV && !shader_stage_valid(info))return false;
    }
    return vertex.info.stage==SDL_GPU_SHADERSTAGE_VERTEX && !vertex.info.num_samplers &&
        fragment.info.stage==SDL_GPU_SHADERSTAGE_FRAGMENT && fragment.info.num_samplers==2;
}
}
