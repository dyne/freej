#pragma once
#include "frame_storage.h"
#include "picture_owner.h"
#include "../editor/json.h"
#include "../gpu/color.h"
#include "../gpu/spatial.h"
#include "../gpu/transition.h"
#include <functional>
#include <variant>

namespace freej_engine {
using PictureNativePlan=std::variant<freej_gpu::ColorPlan,freej_gpu::SpatialPlan,freej_gpu::TransitionPlan>;
struct PictureGraphNode {
  enum Kind { source,native,plugin } kind=source;
  std::string id;
  freej_edit::Json parameters;
  std::vector<unsigned> inputs; // Strictly earlier positions, with repeated edges preserved.
  FrameLayout layout{};
  FrameLease frame; // Source snapshot; never a borrowed source or JS object.
  PictureNativePlan plan;
};
using PicturePlugin=std::function<FrameLease(const std::vector<FrameLease>&)>;
struct
#if defined(__GNUC__)
__attribute__((visibility("hidden")))
#endif
PictureGraph {
  std::vector<PictureGraphNode> nodes;
  // Mutable native placements have separate ownership from immutable descriptors.
  std::vector<PicturePlugin> placements;
  // Audited placements keep their setup and reset path before a shader draw.
  std::vector<std::function<void()>> prepare_audited;
  double seconds=0;
  bool render=false;
  std::shared_ptr<PictureOwner> owner;
  std::shared_ptr<PictureScreenState> output;
  std::uint64_t publication=0;
  FrameLease result;
  freej_edit::Json trace=freej_edit::Json::Object{};
  bool presented=false;
  bool deferred=false;
};
#if defined(__GNUC__)
__attribute__((visibility("hidden")))
#endif
void picture_graph_cpu(PictureGraph&,const char *reason);
}
