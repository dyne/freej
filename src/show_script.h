// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <jsapi.h>
#include <cstdint>
#include <string_view>

namespace freej_show {

JSContext *new_context();
JSObject *new_global(JSContext *);
bool init_global(JSContext *, JS::HandleObject);
bool evaluate(JSContext *, const char *name, std::string_view source);

struct Clock {
  std::int64_t frame, fps_num, fps_den, end;
};

// One per realm. The host enters the realm before dispatch.
class FrameCallback {
  JS::PersistentRootedValue function_;
public:
  bool initialized() const { return function_.initialized(); }
  void init(JSContext *cx, JS::HandleValue function) { function_.init(cx, function); }
  bool dispatch(JSContext *);
};

// Each native adapter supplies this view of the current script. The pointers
// are borrowed only for the duration of a SpiderMonkey binding.
struct HostState {
  FrameCallback *callback;
  std::uint32_t *random;
  Clock clock;
};
HostState host_state(JSContext *);
}
