#pragma once
#include "frame_storage.h"
#include <layer.h>
namespace freej_engine {
inline FrameLease FrameAccess::raw_layer(const Layer &layer) {return layer.frames_->acquire();}
inline const std::optional<freej_svg::Placement> &FrameAccess::svg_placement(const Layer &layer) {
    return layer.frames_->svg_placement_;
}
inline void FrameAccess::set_svg_placement(Layer &layer, std::optional<freej_svg::Placement> placement) {
    layer.frames_->svg_placement_ = placement;
}
}
