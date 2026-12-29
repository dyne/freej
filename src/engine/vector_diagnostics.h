#pragma once

#include "../vector_painter.h"
#ifdef WITH_CAIRO
#include "frame_diagnostics.h"

namespace freej_engine::observation {

// Keep native timing outside the shared painter. Its source is part of the
// WASI SDK identity and both WASI consumers build without exceptions.
inline bool apply_vector_command(VectorPainter &painter, const VectorCommand &command) {
  const bool gradient = command.op == VectorOp::linear_gradient || command.op == VectorOp::radial_gradient ||
    command.op == VectorOp::gradient_stop || command.op == VectorOp::use_gradient;
  Phase drawing(gradient ? Stage::gradient : Stage::raster);
  return painter.apply(command);
}

} // namespace freej_engine::observation
#endif
