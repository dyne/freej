#pragma once
#include <jsapi.h>
#include <js/ValueArray.h>
#include <string>
bool js_get_int(JSContext *, JS::Value, int32_t &);
bool js_get_double(JSContext *, JS::Value, double &);
bool js_get_string(JSContext *, JS::Value, std::string &);
JSString *js_new_utf8_string(JSContext *, const char *, size_t);
