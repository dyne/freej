#pragma once
#include "fusion.h"
#include "device_owner.h"
#include "resources.h"
namespace freej_gpu {
FrameAdmission render_color_run(DeviceOwner&,std::uint64_t output,const freej_engine::FrameLease&,const std::vector<ColorInput>&,bool fuse,bool download=false);
// Explicit CPU result/observations: materializes once per declared run boundary.
ChainResult chain_gpu(DeviceOwner&,std::uint64_t output,const ChainInput&);
}
