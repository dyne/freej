// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "portable_operations.h"

namespace freej_engine {
/// Automatic effects may recover on the CPU. Required GPU effects never may.
struct LiveEffect {
  freej_ops::Operation operation{};
  freej_ops::Glow glow{};
  enum class Route { automatic, cpu, gpu } route=Route::automatic;
  explicit operator bool() const { return operation!=freej_ops::Operation{}; }
};
}
