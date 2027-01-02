// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include "portable_operations.h"

namespace freej_engine {
/// One explicit post-filter operation, evaluated before placement.
struct LiveEffect {
  freej_ops::Operation operation{};
  freej_ops::Glow glow{};
  explicit operator bool() const { return operation!=freej_ops::Operation{}; }
};
}
