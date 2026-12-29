#pragma once
#include "vector_painter.h"
#ifdef WITH_CAIRO
#include <algorithm>
#include <tuple>

namespace freej_vector {
inline constexpr unsigned operation_limit = 65536;
inline constexpr unsigned dash_limit = 32;
inline constexpr auto argument_limit = std::tuple_size_v<decltype(VectorCommand::args)>;

inline const VectorOpSpec *lookup(std::string_view name, std::size_t count) {
  for (const auto &spec : vector_ops())
    if (spec.name == name && count >= spec.min_args && count <= spec.max_args && count <= argument_limit)
      return &spec;
  return nullptr;
}

inline bool dash_argument(VectorOp op, unsigned index) {
  return op == VectorOp::line_dash && index == 0;
}
} // namespace freej_vector
#endif
