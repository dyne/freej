// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <cstdint>
#include <vector>

namespace freej_image {

using Bytes = std::vector<std::uint8_t>;

struct Image {
    int width = 0, height = 0;
    Bytes pixels; // tightly packed, straight RGBA in source coordinates
};

enum class Selection { light, dark, alpha, color, edges };

struct Options {
    Selection mode = Selection::light;
    int threshold = -1; // automatic luminance split, or 1 for alpha
    int color = 0, tolerance = 24;
    int edgeThreshold = 48, cornerThreshold = 24;
    int minDistance = 8, maxPoints = 256;
    int minArea = 4, maxRegions = 64;
};

struct Point {
    int x, y, score;
};

struct Region {
    int x, y, width, height, area;
    double cx, cy;
    bool complete = true;
    std::vector<std::vector<int>> contours; // flat x,y pairs on pixel boundaries
};

struct Analysis {
    int threshold = -1;
    Bytes luma, contrast, strength, edges;
    std::vector<std::int16_t> gx, gy;
    std::vector<std::uint16_t> labels;
    std::vector<Point> points;
    std::vector<Region> regions;
};

void check_size(int width, int height);
// All planes are top-left, row-major. Labels are zero for background,
// otherwise regions[label-1] describes the selected four-connected shape.
// Invalid dimensions, buffer lengths and options throw std::invalid_argument.
Analysis analyze(const Image &, const Options & = {});

} // namespace freej_image
