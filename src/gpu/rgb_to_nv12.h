// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <SDL3/SDL_gpu.h>
#include <optional>

namespace freej_gpu {

struct Nv12Layout {
    Uint32 width, height, stride;
    Uint32 uv_offset() const { return stride * height; }
    Uint32 bytes() const { return stride * (height + height / 2); }
    Uint32 logical_bytes() const { return width * (height + height / 2); }
};

std::optional<Nv12Layout> nv12_layout(Uint32 width, Uint32 height);
SDL_GPUComputePipelineCreateInfo nv12_compute_shader();

// Private Vulkan pipeline. The caller owns the source and both destination
// buffers, reserves them in its budget and retains them through the fence.
class Nv12Converter {
public:
    static bool supports(SDL_GPUDevice *, SDL_GPUTextureFormat);
    explicit Nv12Converter(SDL_GPUDevice *);
    ~Nv12Converter();
    Nv12Converter(const Nv12Converter &) = delete;
    Nv12Converter &operator=(const Nv12Converter &) = delete;
    explicit operator bool() const { return pipeline_ && sampler_; }

    // Record after composition on the same command buffer. The output storage
    // and download buffers must each hold layout.bytes(). Read after the fence.
    bool record(SDL_GPUCommandBuffer *, SDL_GPUTexture *, SDL_GPUBuffer *,
                SDL_GPUTransferBuffer *, const Nv12Layout &) const;

private:
    SDL_GPUDevice *device_;
    SDL_GPUComputePipeline *pipeline_ = nullptr;
    SDL_GPUSampler *sampler_ = nullptr;
};

}
