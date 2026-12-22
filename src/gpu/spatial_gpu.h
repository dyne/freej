#pragma once
#include "spatial.h"
#include "device_owner.h"
#include "resources.h"
namespace freej_gpu {
FrameAdmission render_spatial(DeviceOwner&,std::uint64_t output,const SpatialInput&,bool download=false);
}
