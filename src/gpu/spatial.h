#pragma once
#include "engine/frame_storage.h"
#include "engine/portable_operations.h"
#include <array>
#include <optional>
#include <string>
#include <vector>
namespace freej_gpu {
struct SpatialInput {
  freej_engine::FrameLease frame; // Absent for the native procedural source.
  freej_ops::Operation source{}; // Zero for a supplied raster, or a portable generator.
  unsigned width=0,height=0,radius=0; // Generator extent; radius 0..8.
  std::chrono::nanoseconds clock{}; // Explicit nonnegative timeline clock.
  std::uint32_t value=0;
  std::string plugin;
  std::optional<freej_ops::Convolution> convolution;
  std::optional<freej_ops::Glow> glow;
  freej_ops::Operation filter{};
  bool generates() const { return source != freej_ops::Operation{}; }
};
struct SpatialPlan {
  SpatialInput input;
  unsigned width=0,height=0,phase=0;
  std::array<int,9> weights{}; // Center then symmetric distances; Q14 sum=16384.
  const char *reason="invalid-spatial";
  bool needs_scratch() const { return input.radius || (input.glow && input.glow->gain); }
  unsigned passes() const {
    if (input.glow && input.glow->gain) return input.glow->radius ? 4 : 2;
    return input.radius ? 2 + unsigned(input.generates()) : 1;
  }
  explicit operator bool() const;
};
SpatialPlan plan_spatial(const SpatialInput&);
std::vector<std::uint32_t> spatial_scalar(const SpatialPlan&);
}
