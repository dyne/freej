#pragma once
#include "shader_registry.h"
#include <string_view>

namespace freej::gpu {
// Isolated fixture only. This table never enables a production application.
SDL_GPUShaderFormat fixture_format(std::string_view driver) noexcept;
std::span<const ShaderAsset> portable_shader_assets(SDL_GPUShaderFormat) noexcept;
bool placement_shader_pair_valid(const ShaderAsset&,const ShaderAsset&) noexcept;
}
