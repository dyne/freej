#pragma once
#include "snapshot.h"
#include <SDL3/SDL.h>
#include <array>

namespace freej_gpu {
// CPU-only admission, before resource allocation. No transformed pixel buffer.
struct Placement {
  SDL_Rect destination{}, scissor{};
  // std140 ivec4s: origin/mode/flip, inverse matrix, base/source size,
  // operation/constant alpha/final opacity/qualified SDL profile, clip x/width.
  std::array<std::int32_t,20> sampling{};
  const char *reason = "none";
  bool supported() const;
  bool empty() const { return !scissor.w || !scissor.h; }
  bool reads_destination() const { return !empty() && (sampling[12]!=0 || sampling[14]!=255); }
};
Placement plan_placement(const FrozenDraw&, int width, int height, bool live=false);
// 0 scalar, 1 SSE2 surface-alpha byte tails; -1 unqualified SDL arithmetic.
int blend_profile();

// Borrowed device within one native operation, destroyed before that operation
// ends. SDL defers releases of resources referenced by submitted command buffers.
class PlacementRenderer final {
public:
  explicit PlacementRenderer(SDL_GPUDevice*);
  ~PlacementRenderer();
  PlacementRenderer(const PlacementRenderer&)=delete;
  PlacementRenderer& operator=(const PlacementRenderer&)=delete;
  void encode(SDL_GPUCommandBuffer*, SDL_GPUTexture*, int width, int height,
              const std::vector<Placement>&, const std::vector<SDL_GPUTexture*>&);
  std::uint64_t composite(SDL_GPUCommandBuffer*,SDL_GPUTexture*,SDL_GPUTexture*,int width,int height,
                 const std::vector<Placement>&,const std::vector<SDL_GPUTexture*>&,
                 const std::array<float,4>& clear={0,0,0,0},SDL_GPUTexture *initial=nullptr);
private:
  SDL_GPUDevice *device_;
  SDL_GPUShader *vertex_=nullptr, *fragment_=nullptr;
  SDL_GPUGraphicsPipeline *pipeline_=nullptr;
  SDL_GPUSampler *sampler_=nullptr;
  void release();
};
}
