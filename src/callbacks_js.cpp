/*  FreeJ
 *
 *  Copyright (C) 2004
 *  Silvano Galliani aka kysucix <kysucix@dyne.org>
 *  Denis Rojo aka jaromil <jaromil@dyne.org>
 *
 * This source code is free software; you can redistribute it and/or
 * modify it under the terms of the GNU Public License as published 
 * by the Free Software Foundation; either version 2 of the License,
 * or (at your option) any later version.
 *
 * This source code is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.
 * Please refer to the GNU Public License for more details.
 *
 * You should have received a copy of the GNU Public License along with
 * this source code; if not, write to:
 * Free Software Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 *
 * "$Id: jsparser.cpp 658 2005-08-19 11:59:42Z jaromil $"
 *
 */

#include <callbacks_js.h>
#include <jsparser.h>
#include <jsparser_data.h>
#include "show_object_bindings.h"
#include <js/ErrorReport.h>
#include <js/String.h>
#include <js/StableStringChars.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <new>

#ifdef WITH_PDF
#include "pdf_layer_js.h"
#endif
#ifdef FREEJ_WITH_BLENDER
#include "blender_layer_js.h"
#endif
#ifdef WITH_LUNASVG
#include "lunasvg_layer_js.h"
#endif

const JSClassOps freej_wrapper_ops = {};
bool stop_script;
void js_sigint_handler(int) { stop_script = true; }

JsExecutionContext *js_execution(JSContext *cx) {
    auto *realm = JS::GetCurrentRealmOrNull(cx);
    return realm ? static_cast<JsExecutionContext *>(JS::GetRealmPrivate(realm)) : nullptr;
}

JsParser *js_get_parser(JSContext *cx) {
    auto *execution = js_execution(cx);
    if (!execution) {
        JS_ReportErrorASCII(cx, "FreeJ callback has no owning execution");
        return nullptr;
    }
    return execution->owner_parser();
}

Context *js_get_owner(JSContext *cx) {
    auto *parser = js_get_parser(cx);
    return parser ? parser->owner() : nullptr;
}

bool js_static_branch_callback(JSContext *cx) {
    auto *execution = js_execution(cx);
    return !execution || execution->owner_parser()->branch_callback(cx, nullptr);
}

JSObject *js_new_wrapper(JSContext *cx, const JSClass *clasp) {
    JS::RootedObject global(cx, JS::CurrentGlobalOrNull(cx));
    JS::RootedValue constructor(cx), prototype(cx);
    if (!JS_GetProperty(cx, global, clasp->name, &constructor) || !constructor.isObject())
        return nullptr;
    JS::RootedObject ctor(cx, &constructor.toObject());
    if (!JS_GetProperty(cx, ctor, "prototype", &prototype) || !prototype.isObject())
        return nullptr;
    JS::RootedObject proto(cx, &prototype.toObject());
    return JS_NewObjectWithGivenProto(cx, clasp, proto);
}

#include "script_values.h"

template <typename Filename>
static const char *report_filename(const Filename &filename) {
    if constexpr (requires { filename.c_str(); })
        return filename.c_str();
    else
        return filename;
}

void js_report_exception(JSContext *cx) {
    if (!JS_IsExceptionPending(cx))
        return;
    JS::ExceptionStack exception(cx);
    JS::ErrorReportBuilder report(cx);
    if (JS::StealPendingExceptionStack(cx, &exception) &&
        report.init(cx, exception, JS::ErrorReportBuilder::NoSideEffects))
    {
        const auto *error = report.report();
        if (error->filename)
            ::error("script error in %s:%u", report_filename(error->filename), error->lineno);
        JS::PrintError(stderr, report, false);
    }
    JS_ClearPendingException(cx);
}

void *js_get_native(JSContext *cx, JS::Value value, const JSClass *base) {
  if (!value.isObject()) return nullptr;
  JS::RootedObject object(cx, &value.toObject());
  const JSClass *actual = JS::GetClass(object);
  const auto live_native = [&]() -> void * {
    auto *native = js_private(object);
    return native && js_borrowed_object_alive(cx, object, native) ? native : nullptr;
  };
  if (actual == base) {
    return live_native();
  }
  // The actual JSClass determines the native type stored in the private slot.
  static const struct {
    const JSClass *wrapper;
    const JSClass *family;
  } derived[] = {
    {&geometry_layer_class, &layer_class},
    {&generator_layer_class, &layer_class},
    {&image_layer_class, &layer_class},
    {&cam_layer_class, &layer_class},
#ifdef WITH_FFMPEG
    {&video_layer_class, &layer_class},
#endif
#ifdef WITH_TEXTLAYER
    {&txt_layer_class, &layer_class},
#endif
#ifdef WITH_XGRAB
    {&js_xgrab_class, &layer_class},
#endif
#ifdef WITH_CAIRO
    {&vector_layer_class, &layer_class},
#endif
#ifdef WITH_LUNASVG
    {&svg_layer_class, &layer_class},
#endif
#ifdef WITH_PDF
    {&pdf_layer_class, &layer_class},
#endif
#ifdef FREEJ_WITH_BLENDER
    {&blender_layer_class, &layer_class},
#endif
    {&js_kbd_ctrl_class, &js_ctrl_class},
    {&js_mouse_ctrl_class, &js_ctrl_class},
    {&js_joy_ctrl_class, &js_ctrl_class},
    {&js_trigger_ctrl_class, &js_ctrl_class},
    {&js_vimo_ctrl_class, &js_ctrl_class},
    {&js_osc_ctrl_class, &js_ctrl_class},
#ifdef WITH_MIDI
    {&js_midi_ctrl_class, &js_ctrl_class},
#endif
#ifdef WITH_CWIID
    {&js_wii_ctrl_class, &js_ctrl_class},
#endif
  };
  const bool match = std::any_of(std::begin(derived), std::end(derived),
      [actual, base](const auto &entry) {
        return entry.wrapper == actual && entry.family == base;
      });
  return match ? live_native() : nullptr;
}

