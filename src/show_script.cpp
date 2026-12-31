// SPDX-License-Identifier: GPL-3.0-or-later
// FreeJ JavaScript bindings, originally by Denis Roio and Silvano Galliani.
#include <config.h>
#include "show_script.h"
#include "image_analysis_js.h"
#include <callbacks_js.h>
#include <js/CompilationAndEvaluation.h>
#include <js/CompileOptions.h>
#include <js/Initialization.h>
#include <js/SourceText.h>
#include <cstdio>
#include <ctime>
#include <cstring>
#include <filesystem>
#include <memory>

namespace freej_show {

JSContext *new_context() {
  if (!JS_IsInitialized()) return nullptr;
#ifndef FREEJ_USE_SYSTEM_MOZJS
  if (std::strcmp(JS_GetImplementationVersion(), "JavaScript-C" FREEJ_MOZJS_VERSION) != 0)
    return nullptr;
#endif
  return JS_NewContext(32 * 1024 * 1024);
}

JSObject *new_global(JSContext *cx) {
  static const JSClass global_class = {"FreeJ", JSCLASS_GLOBAL_FLAGS, &JS::DefaultGlobalClassOps};
  JS::RealmOptions options;
  return JS_NewGlobalObject(cx, &global_class, nullptr, JS::FireOnNewGlobalHook, options);
}

bool evaluate(JSContext *cx, const char *name, std::string_view source) {
  JS::CompileOptions options(cx);
  options.setFileAndLine(name, 1);
  JS::SourceText<mozilla::Utf8Unit> text;
  JS::RootedValue result(cx);
  return text.init(cx, source.data(), source.size(), JS::SourceOwnership::Borrowed) &&
         JS::Evaluate(cx, options, text, &result);
}

bool FrameCallback::dispatch(JSContext *cx) {
  JS::RootedValue function(cx, function_), result(cx);
  return JS::Call(cx, JS::UndefinedHandleValue, function, JS::HandleValueArray::empty(), &result);
}

namespace {
JS(on_show_frame) {
  if (!argc || !argv[0].isObject() || !JS::IsCallable(&argv[0].toObject()))
    JS_ERROR("expected on_show_frame(callback)");
  auto *callback = host_state(cx).callback;
  if (!callback || callback->initialized())
    JS_ERROR("register one on_show_frame callback per show");
  callback->init(cx, argv[0]);
  return true;
}

JS(show_time) {
  const auto clock = host_state(cx).clock;
  if (!clock.fps_num) return false;
  JS::RootedObject result(cx, JS_NewPlainObject(cx));
  const auto num = double(clock.frame) * double(clock.fps_den);
  const auto den = double(clock.fps_num);
  if (!result ||
      !JS_DefineProperty(cx, result, "frame", double(clock.frame), JSPROP_ENUMERATE) ||
      !JS_DefineProperty(cx, result, "num", num, JSPROP_ENUMERATE) ||
      !JS_DefineProperty(cx, result, "den", den, JSPROP_ENUMERATE) ||
      !JS_DefineProperty(cx, result, "seconds", num / den, JSPROP_ENUMERATE) ||
      !JS_DefineProperty(cx, result, "finished", clock.end >= 0 && clock.frame >= clock.end, JSPROP_ENUMERATE))
    return false;
  rval.setObject(*result);
  return true;
}

FILE *open_script_data(const std::string &file) {
  if (file.find('\0') != std::string::npos) return nullptr;
#ifdef _WIN32
  try { return _wfopen(std::filesystem::u8path(file).c_str(), L"rb"); }
  catch (const std::exception &) { return nullptr; }
#else
  return fopen(file.c_str(), "rb");
#endif
}

JS(js_gc) {
  JS_GC(cx);
  return true;
}

JS(freej_strstr) {
  if (argc < 2) {
    JS_ReportErrorUTF8(cx, "strstr requires two strings");
    return false;
  }
  std::string haystack, needle;
  if (!js_get_string(cx, argv[0], haystack) || !js_get_string(cx, argv[1], needle))
    return false;
  rval.setNumber(strstr(haystack.c_str(), needle.c_str()) != nullptr);
  return true;
}

JS(read_file) {
  JS_CHECK_ARGC(1);
  std::string file;
  if (!js_get_string(cx, argv[0], file))
    return false;
  std::string encoding;
  if (argc > 1 && (!js_get_string(cx, argv[1], encoding) || encoding != "utf-8")) {
    if (!JS_IsExceptionPending(cx)) JS_ReportErrorASCII(cx, "expected utf-8 encoding");
    return false;
  }
  FILE *fd = open_script_data(file);
  if (!fd) {
    rval.set(JS::NullValue());
    return true;
  }

  fseek(fd, 0, SEEK_END);
  const long length = ftell(fd);
  rewind(fd);
  char *bytes = length < 0 ? nullptr : static_cast<char *>(malloc(size_t(length) + 1));
  if (!bytes) {
    fclose(fd);
    if (length < 0)
      JS_ReportErrorUTF8(cx, "could not measure file %s", file.c_str());
    else
      JS_ReportOutOfMemory(cx);
    return false;
  }
  const size_t count = fread(bytes, 1, length, fd);
  const bool failed = ferror(fd);
  fclose(fd);
  JSString *text = nullptr;
  if (!failed) text = encoding.empty() ? JS_NewStringCopyN(cx, bytes, count) : js_new_utf8_string(cx, bytes, count);
  free(bytes);
  if (failed)
    JS_ReportErrorUTF8(cx, "could not read file %s", file.c_str());
  if (!text)
    return false;
  rval.set(JS::StringValue(text));
  return true;
}

JS(file_to_strings) {
  JS_CHECK_ARGC(1);
  std::string file;
  if (!js_get_string(cx, argv[0], file))
    return false;
  std::unique_ptr<FILE, decltype(&fclose)> fd(open_script_data(file), fclose);
  if (!fd) {
    rval.set(JS::NullValue());
    return true;
  }
  JS::RootedObject array(cx, JS::NewArrayObject(cx, 0));
  if (!array)
    return false;

  std::string word;
  int index = 0;
  try {
    for (int c = fgetc(fd.get()); ; c = fgetc(fd.get())) {
      if (c >= 0x80 || (c != EOF && isgraph(c))) {
        word.push_back(static_cast<char>(c));
      } else if (!word.empty()) {
        JSString *text = js_new_utf8_string(cx, word.data(), word.size());
        if (!text)
          return false;
        JS::RootedValue value(cx, JS::StringValue(text));
        if (!JS_SetElement(cx, array, index++, value))
          return false;
        word.clear();
      }
      if (c == EOF)
        break;
    }
  } catch (const std::bad_alloc &) {
    JS_ReportOutOfMemory(cx);
    return false;
  }
  if (ferror(fd.get()))
    JS_ERROR("could not read word list");
  rval.set(JS::ObjectOrNullValue(array));
  return true;
}

JS(rand) {
  auto *state = host_state(cx).random;
  if (!state) return false;
  *state = *state * 1073741789u + 32749u;
  rval.setNumber(*state);
  return true;
}

JS(srand) {
  auto *state = host_state(cx).random;
  if (!state) return false;
  int32_t seed;
  if (argc == 0)
    seed = static_cast<int32_t>(time(nullptr));
  else if (!js_get_int(cx, argv[0], seed))
    return false;
  *state = seed;
  return true;
}
}

bool init_global(JSContext *cx, JS::HandleObject global) {
  static const JSFunctionSpec functions[] = {
    JS_FN("on_show_frame", js_method<on_show_frame>, 1, 0),
    JS_FN("show_time", js_method<show_time>, 0, 0),
    JS_FN("rand", js_method<rand>, 0, 0),
    JS_FN("srand", js_method<srand>, 1, 0),
    JS_FN("strstr", js_method<freej_strstr>, 2, 0),
    JS_FN("read_file", js_method<read_file>, 1, 0),
    JS_FN("file_to_strings", js_method<file_to_strings>, 1, 0),
    JS_FN("analyze_rgba", freej_image::analyze_rgba, 1, 0),
    JS_FN("gc", js_method<js_gc>, 0, 0),
    JS_FS_END
  };
  return JS::InitRealmStandardClasses(cx) && JS_DefineFunctions(cx, global, functions);
}
}
