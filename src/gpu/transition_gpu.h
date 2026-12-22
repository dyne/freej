#pragma once
#include "transition.h"
#include "device_owner.h"
#include "resources.h"
namespace freej_gpu {
// Whole-operation preflight before GPU resources; returns a submitted token.
// Caller owns consumer release and any explicit validation download.
FrameAdmission render_transition(DeviceOwner&,std::uint64_t output,const TransitionInput&,bool download=false);
}
