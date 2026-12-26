#pragma once
#include "device_owner.h"
#include "resources.h"
#include "../engine/picture_graph.h"
#ifndef FREEJ_NATIVE_GPU_EFFECTS
#define FREEJ_NATIVE_GPU_EFFECTS 0
#endif
namespace freej_gpu {
bool encode_picture_color(DeviceOwner&,FrameToken,const ColorPlan&,const std::vector<GraphTextureInput>&);
bool encode_picture_spatial(DeviceOwner&,FrameToken,const SpatialPlan&,const std::vector<GraphTextureInput>&);
bool encode_picture_transition(DeviceOwner&,FrameToken,const TransitionPlan&,const std::vector<GraphTextureInput>&);
FrameToken execute_picture_graph(DeviceOwner&,std::uint64_t,freej_engine::PictureGraph&,const std::function<bool()> &reserve_output={},bool fail_after_plugin=false,bool fail_admission=false,bool fail_trace=false);
}
