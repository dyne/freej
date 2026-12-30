#pragma once

#include "svg_raster_placement.h"

#include <jsapi.h>
#include <js/Array.h>
#include <cmath>

namespace freej_svg {

inline bool read_pick_coordinate(JS::HandleValue value, double &coordinate) {
    if (!value.isNumber()) return false;
    coordinate = value.toNumber();
    return std::isfinite(coordinate);
}

inline bool read_placement(JSContext *cx, JS::HandleValue value, Placement &place) {
    if (!value.isObject()) return false;
    JS::RootedObject object(cx, &value.toObject());
    JS::RootedValue field(cx);
    const auto exactInteger = [&](int &target) {
        if (!field.isNumber()) return false;
        const auto n = field.toNumber();
        if (!(n >= -Placement::limit && n <= Placement::limit && std::trunc(n) == n)) return false;
        target = int(n);
        return true;
    };
    const auto integer = [&](const char *name, int &target) {
        if (!JS_GetProperty(cx, object, name, &field)) return false;
        return field.isUndefined() || exactInteger(target);
    };
    const auto flag = [&](const char *name, bool &target) {
        if (!JS_GetProperty(cx, object, name, &field)) return false;
        if (field.isUndefined()) return true;
        if (!field.isBoolean()) return false;
        target = field.toBoolean();
        return true;
    };
    int degrees = 0;
    if (!integer("x", place.x) || !integer("y", place.y) ||
        !integer("width", place.width) || !integer("height", place.height) ||
        !integer("opacity", place.opacity) || !integer("rotate", degrees) ||
        degrees < 0 || degrees > 270 || degrees % 90 ||
        !flag("flipX", place.flipX) || !flag("flipY", place.flipY) ||
        !JS_GetProperty(cx, object, "crop", &field))
        return false;
    place.turns = degrees / 90;
    if (!field.isUndefined()) {
        bool isArray;
        std::uint32_t length;
        if (!field.isObject() || !JS::IsArrayObject(cx, field, &isArray) || !isArray) return false;
        JS::RootedObject crop(cx, &field.toObject());
        if (!JS::GetArrayLength(cx, crop, &length) || length != 4) return false;
        int *edges[]{&place.crop.left, &place.crop.top, &place.crop.right, &place.crop.bottom};
        for (unsigned i = 0; i < 4; ++i) {
            if (!JS_GetElement(cx, crop, i, &field) || !exactInteger(*edges[i])) return false;
        }
    }
    return place.valid();
}

} // namespace freej_svg
