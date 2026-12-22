#pragma once
#include "color.h"
#include "device_owner.h"
#include "resources.h"
namespace freej_gpu {
FrameAdmission render_color(DeviceOwner&,std::uint64_t output,const ColorInput&,bool download=false);
}
