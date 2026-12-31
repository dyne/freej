#pragma once
#include "script_values.h"
#include <filter_instance.h>
#include <layout_fit.h>
#include <SDL3/SDL.h>
#include <optional>
namespace freej_show {
struct Placement {
  std::optional<SDL_Rect> box;
  LayoutFit fit = LayoutFit::contain;
  Uint8 opacity = 255;
};
bool placement(JSContext *, unsigned, const JS::HandleValueArray &, Placement &);
bool duration(JSContext *, unsigned, const JS::HandleValueArray &, double &);
bool parameter(JSContext *, FilterInstance &, unsigned, const JS::HandleValueArray &, bool strict=true);
bool unary_filter(JSContext *, FilterInstance &, bool require_frei0r);
}
