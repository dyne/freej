#include "script_values.h"
#include <js/String.h>
#include <js/StableStringChars.h>
#include <js/CharacterEncoding.h>
#include <cmath>
#include <limits>
#include <new>
bool js_get_int(JSContext *cx, JS::Value value, int32_t &result) {
    double number;
    if (!js_get_double(cx, value, number))
        return false;
    double rounded = std::floor(number + 0.5);
    if (rounded < std::numeric_limits<int32_t>::min() || rounded > std::numeric_limits<int32_t>::max()) {
        JS_ReportErrorASCII(cx, "number is outside the integer range");
        return false;
    }
    result = static_cast<int32_t>(rounded);
    return true;
}

bool js_get_double(JSContext *cx, JS::Value value, double &result) {
    if (!value.isNumber()) {
        JS_ReportErrorASCII(cx, "argument is not a number");
        return false;
    }
    result = value.toNumber();
    if (!std::isfinite(result)) {
        JS_ReportErrorASCII(cx, "argument must be a finite number");
        return false;
    }
    return true;
}

bool js_get_string(JSContext *cx, JS::Value value, std::string &result) {
    if (!value.isString()) {
        JS_ReportErrorASCII(cx, "argument is not a string");
        return false;
    }
    JS::RootedString string(cx, value.toString());
    JS::Rooted<JSLinearString *> linear(cx, JS_EnsureLinearString(cx, string));
    if (!linear)
        return false;
    JS::AutoStableStringChars chars(cx);
    if (!chars.initTwoByte(cx, string))
        return false;
    const auto text = chars.twoByteRange();
    for (size_t i = 0; i < text.length(); ++i) {
        char16_t c = text[i];
        if (c >= 0xd800 && c <= 0xdfff &&
            (c >= 0xdc00 || ++i == text.length() || text[i] < 0xdc00 || text[i] > 0xdfff)) {
            JS_ReportErrorASCII(cx, "string contains an unpaired UTF-16 surrogate");
            return false;
        }
    }
    auto bytes = JS_EncodeStringToUTF8(cx, string);
    if (!bytes)
        return false;
    try {
        result.assign(bytes.get(), JS::GetDeflatedUTF8StringLength(linear));
        return true;
    } catch (const std::bad_alloc &) {
        JS_ReportOutOfMemory(cx);
        return false;
    }
}

JSString *js_new_utf8_string(JSContext *cx, const char *text, size_t length) {
    return JS_NewStringCopyUTF8N(cx, JS::UTF8Chars(text ? text : "", length));
}
