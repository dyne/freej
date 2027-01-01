// SPDX-License-Identifier: GPL-3.0-or-later
#include "rgb_to_nv12.h"
#include "rgb_to_nv12_shader.h"

#include <bit>
#include <cstring>

namespace freej_gpu {

std::optional<Nv12Layout> nv12_layout(Uint32 width, Uint32 height)
{
    if (!width || height < 12 || width > 8192 || height > 8192 || (width | height) % 2)
        return std::nullopt;
    return Nv12Layout{width, height, (width + 3u) & ~3u};
}

bool Nv12Converter::supports(SDL_GPUDevice *device, SDL_GPUTextureFormat format)
{
    return std::endian::native == std::endian::little && device &&
        format == SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM &&
        std::strcmp(SDL_GetGPUDeviceDriver(device), "vulkan") == 0 &&
        SDL_GPUTextureSupportsFormat(device, format, SDL_GPU_TEXTURETYPE_2D,
                                    SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET);
}

SDL_GPUComputePipelineCreateInfo nv12_compute_shader()
{
    SDL_GPUComputePipelineCreateInfo shader{};
    shader.code = rgb_to_nv12_spirv;
    shader.code_size = sizeof(rgb_to_nv12_spirv);
    shader.entrypoint = "main";
    shader.format = SDL_GPU_SHADERFORMAT_SPIRV;
    shader.num_samplers = 1;
    shader.num_readwrite_storage_buffers = 1;
    shader.num_uniform_buffers = 1;
    shader.threadcount_x = shader.threadcount_y = 8;
    shader.threadcount_z = 1;
    return shader;
}

Nv12Converter::Nv12Converter(SDL_GPUDevice *device) : device_(device)
{
    if (!supports(device, SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM))
        return;
    const auto shader = nv12_compute_shader();
    pipeline_ = SDL_CreateGPUComputePipeline(device, &shader);
    if (!pipeline_)
        return;
    SDL_GPUSamplerCreateInfo sample{};
    sample.address_mode_u = sample.address_mode_v = sample.address_mode_w =
        SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    sampler_ = SDL_CreateGPUSampler(device, &sample);
}

Nv12Converter::~Nv12Converter()
{
    if (sampler_)
        SDL_ReleaseGPUSampler(device_, sampler_);
    if (pipeline_)
        SDL_ReleaseGPUComputePipeline(device_, pipeline_);
}

bool Nv12Converter::record(SDL_GPUCommandBuffer *command, SDL_GPUTexture *source,
                           SDL_GPUBuffer *output, SDL_GPUTransferBuffer *download,
                           const Nv12Layout &layout) const
{
    const auto expected = nv12_layout(layout.width, layout.height);
    if (!expected || expected->stride != layout.stride || !*this ||
        !command || !source || !output || !download)
        return false;

    const SDL_GPUStorageBufferReadWriteBinding destination{output, false, 0, 0, 0};
    auto *compute = SDL_BeginGPUComputePass(command, nullptr, 0, &destination, 1);
    if (!compute)
        return false;
    SDL_BindGPUComputePipeline(compute, pipeline_);
    const SDL_GPUTextureSamplerBinding input{source, sampler_};
    SDL_BindGPUComputeSamplers(compute, 0, &input, 1);
    const Uint32 geometry[]{layout.width, layout.height, layout.stride / 4, 0};
    SDL_PushGPUComputeUniformData(command, 0, geometry, sizeof(geometry));
    SDL_DispatchGPUCompute(compute, (layout.stride / 4 + 7) / 8, (layout.height / 2 + 7) / 8, 1);
    SDL_EndGPUComputePass(compute);

    auto *copy = SDL_BeginGPUCopyPass(command);
    if (!copy)
        return false;
    const SDL_GPUBufferRegion region{output, 0, layout.bytes()};
    const SDL_GPUTransferBufferLocation target{download, 0};
    SDL_DownloadFromGPUBuffer(copy, &region, &target);
    SDL_EndGPUCopyPass(copy);
    return true;
}

}
