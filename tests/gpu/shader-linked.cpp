#include "gpu/shader_registry.h"
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

int main(int argc, char** argv) {
    auto shaders = freej::gpu::shader_assets();
    if (shaders.size() != 12) return 1;
    const char* names[] = {"quad.vert", "texture.frag", "solid.frag", "placement.frag", "placement.vert", "present.frag", "transition.frag", "color.frag", "generate.frag", "blur.frag", "fusion.frag", "editor.frag"};
    for (size_t i = 0; i < shaders.size(); ++i) {
        const auto& shader = shaders[i];
        if (std::strcmp(shader.name, names[i]) ||
            shader.info.stage != (i == 0 || i == 4 ? SDL_GPU_SHADERSTAGE_VERTEX : SDL_GPU_SHADERSTAGE_FRAGMENT) ||
            shader.info.num_samplers != (i == 6 || i == 11 ? 3u : i == 3 ? 2u : i == 1 || i == 5 || i == 7 || i == 9 || i == 10 ? 1u : 0u)) return 6;
        if (!freej::gpu::shader_stage_valid(shader.info) ||
            reinterpret_cast<std::uintptr_t>(shader.info.code) % 4 ||
            shader.info.num_uniform_buffers != 1 || shader.info.num_storage_buffers ||
            shader.info.num_storage_textures || shader.info.props) return 2;
        auto wrong_stage = shader.info;
        wrong_stage.stage = shader.info.stage == SDL_GPU_SHADERSTAGE_VERTEX
            ? SDL_GPU_SHADERSTAGE_FRAGMENT : SDL_GPU_SHADERSTAGE_VERTEX;
        if (freej::gpu::shader_stage_valid(wrong_stage)) return 3;
        std::vector<Uint8> corrupt(shader.info.code, shader.info.code + shader.info.code_size);
        corrupt[0] ^= 1;
        auto wrong_bytes = shader.info;
        wrong_bytes.code = corrupt.data();
        if (freej::gpu::shader_stage_valid(wrong_bytes)) return 4;
        if (argc == 2) {
            std::filesystem::create_directories(argv[1]);
            std::ofstream out(std::filesystem::path(argv[1]) / (std::string(shader.name) + ".spv"), std::ios::binary);
            out.write(reinterpret_cast<const char*>(shader.info.code), shader.info.code_size);
            if (!out) return 5;
        }
        std::printf("%s: %zu bytes, stage=%u samplers=%u uniforms=%u\n", shader.name,
                    shader.info.code_size, shader.info.stage, shader.info.num_samplers, shader.info.num_uniform_buffers);
    }
    std::printf("gpu-shader-linked: %zu controls passed\n", shaders.size() * 3);
}
