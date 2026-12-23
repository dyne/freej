#pragma once
#include "frame_storage.h"
#include <layer.h>
namespace freej_engine {
inline FrameLease FrameAccess::raw_layer(const Layer &layer) {return layer.frames_->acquire();}
}
