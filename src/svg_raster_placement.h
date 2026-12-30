#pragma once

#include "rgba_pixels.h"
#include <algorithm>
#include <optional>

namespace freej_svg {

struct Pixel { int x, y; };
struct Crop { int left, top, right, bottom; };

// Scaled destination with an optional viewport crop. Flip in source axes,
// rotate clockwise, then stretch the resulting extent to the destination.
struct Placement {
    static constexpr int limit = 8192;
    int x = 0, y = 0, width = 0, height = 0;
    int opacity = 255, turns = 0;
    bool flipX = false, flipY = false;
    Crop crop{0, 0, limit, limit};

    bool valid() const {
        return x >= -limit && x <= limit && y >= -limit && y <= limit &&
            width >= 0 && width <= limit && height >= 0 && height <= limit &&
            opacity >= 0 && opacity <= 255 && turns >= 0 && turns <= 3 &&
            crop.left >= 0 && crop.top >= 0 && crop.right <= limit && crop.bottom <= limit &&
            crop.left <= crop.right && crop.top <= crop.bottom;
    }

    int flags() const { return turns | (int(flipX) << 2) | (int(flipY) << 3); }

    Crop visible(int outputWidth, int outputHeight) const {
        if (!opacity) return {};
        return {std::max(x, crop.left), std::max(y, crop.top),
                std::min({x + width, crop.right, outputWidth}),
                std::min({y + height, crop.bottom, outputHeight})};
    }

    Pixel source(int px, int py, int sw, int sh) const {
        const auto nearest = [](int at, int destination, int extent) {
            return (2 * at + 1) * extent / (2 * destination);
        };
        const int u = nearest(px - x, width, turns % 2 ? sh : sw);
        const int v = nearest(py - y, height, turns % 2 ? sw : sh);
        const int sx = turns == 1 ? v : turns == 2 ? sw - 1 - u : turns == 3 ? sw - 1 - v : u;
        const int sy = turns == 1 ? sh - 1 - u : turns == 2 ? sh - 1 - v : turns == 3 ? u : v;
        return {flipX ? sw - 1 - sx : sx, flipY ? sh - 1 - sy : sy};
    }

    std::optional<Pixel> pick(double px, double py, int sw, int sh, int dw, int dh) const {
        const auto box = visible(dw, dh);
        if (!(px >= box.left && py >= box.top && px < box.right && py < box.bottom))
            return {};
        return source(int(px), int(py), sw, sh);
    }

    std::uint32_t modulate(std::uint32_t word) const {
        return (word & 0x00ffffff) | (((word >> 24) * opacity + 127) / 255 << 24);
    }
};

} // namespace freej_svg
