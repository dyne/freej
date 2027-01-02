// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <config.h>
#include <jsapi.h>
#include <memory>
#include <string>

class Layer;
class FilterInstance;
class Entry;
namespace freej_windows { struct ShowLayer; }
namespace freej_image { struct Image; }

bool js_track_borrowed_object(JSContext *, JS::HandleObject, const Entry &);
bool js_borrowed_object_alive(JSContext *, JS::HandleObject, void *);
bool js_bind_filter(JSContext *, JS::HandleObject, FilterInstance *);

namespace freej_show {
struct Placement;

bool register_layer_members(JSContext *, JS::HandleObject);
extern const JSFunctionSpec image_analysis_methods[];
const JSFunctionSpec *filter_parameter_methods();
bool filter_options(JSContext *, FilterInstance &, unsigned, const JS::HandleValueArray &);
bool read_filter_registration(JSContext *, unsigned, const JS::HandleValueArray &, std::string &);

namespace object_host {
#ifdef HAVE_WINDOWS
using NativeLayer = freej_windows::ShowLayer;
using FilterReference = std::shared_ptr<FilterInstance>;
#else
using NativeLayer = Layer;
using FilterReference = FilterInstance *;
#endif

enum class Compatibility { legacy, strict };
#ifdef HAVE_WINDOWS
inline constexpr auto compatibility = Compatibility::strict;
#else
inline constexpr auto compatibility = Compatibility::legacy;
#endif
enum class LayerAction { start, stop, activate, deactivate };
enum class Receiver { method, property };

NativeLayer *layer(JSContext *, JS::HandleValue, Receiver);
FilterReference filter(JSContext *, JS::HandleValue, bool receiver);
bool change_activity(JSContext *, NativeLayer &, LayerAction);
bool move(JSContext *, NativeLayer &, int x, int y);
bool place(JSContext *, NativeLayer &, const Placement &);
bool blit(JSContext *, NativeLayer &, const std::string &);
bool attach_filter(JSContext *, NativeLayer &, const FilterReference &);
bool dimension(JSContext *, NativeLayer &, bool height, int &value);
bool image_snapshot(JSContext *, JS::HandleValue, freej_image::Image &);
}
}
