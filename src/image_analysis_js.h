// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <image_analysis.h>
#include "script_values.h"
#include <SDL3/SDL.h>

namespace freej_image {

Image snapshot(SDL_Surface *);
bool describe(JSContext *, const Image &, unsigned, const JS::HandleValueArray &, JS::MutableHandleValue);
bool analyze_rgba(JSContext *, unsigned, JS::Value *);

} // namespace freej_image
