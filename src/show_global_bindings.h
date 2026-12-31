// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <jsapi.h>
#include <string>

namespace freej_show {

bool add_layer_binding(JSContext *, unsigned, JS::Value *);

namespace global_host {
// The frame-step host uses a rounded integer rate and ignores the run
// duration for frame count. The duration host accepts [1, 240], including
// fractional rates, and uses the duration to determine how far to advance.
enum class Compatibility { frame_step, duration };
Compatibility compatibility();
bool can_run(JSContext *);
bool run(JSContext *, double seconds);
bool set_rate(JSContext *, double fps);
bool attach_layer(JSContext *, JS::HandleValue, bool &attached);
bool quit(JSContext *);
bool set_clear(JSContext *, bool);
bool dimension(JSContext *, bool height, int &value);
void echo(JSContext *, const std::string &);
}
}
