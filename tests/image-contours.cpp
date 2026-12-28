// SPDX-License-Identifier: GPL-3.0-or-later
#include <image_analysis.h>
#include <iostream>
#include <stdexcept>

namespace {

// Check winding, area and rasterization independently of the tracer.
bool matches(const freej_image::Analysis &map, unsigned id) {
    const auto &region = map.regions[id-1];
    if (!region.complete) return false;
    int twice_area = 0;
    bool inside[16]{};
    for (const auto &ring : region.contours) {
        if (ring.size() < 8 || ring.size()%2) return false;
        for (std::size_t i = 0; i < ring.size(); i += 2) {
            int x = ring[i], y = ring[i+1];
            int u = ring[(i+2)%ring.size()], v = ring[(i+3)%ring.size()];
            if (x < 0 || y < 0 || x > 4 || y > 4 || (x == u) == (y == v)) return false;
            twice_area += x*v - y*u;
            // Cast a horizontal ray from each pixel center.
            for (int j = 0; j < 16; ++j)
                if (x > j%4 && (y > j/4) != (v > j/4)) inside[j] = !inside[j];
        }
    }
    for (int j = 0; j < 16; ++j)
        if (inside[j] != (map.labels[j] == id)) return false;
    return twice_area == 2*region.area;
}

} // namespace

int main() {
    freej_image::Options options;
    options.mode = freej_image::Selection::alpha;
    options.minArea = 1;
    freej_image::Image image{4,4,freej_image::Bytes(64)};
    for (unsigned bits = 0; bits < 65536; ++bits) {
        for (int i = 0; i < 16; ++i) image.pixels[4*i+3] = ((bits >> i)&1)*255;
        const auto map = freej_image::analyze(image,options);
        for (int i = 0; i < 16; ++i) {
            if (bool(map.labels[i]) != bool((bits >> i)&1) || map.labels[i] > map.regions.size()) {
                std::cerr << "Invalid label for mask " << bits << " at " << i << '\n';
                return 1;
            }
        }
        for (unsigned id = 1; id <= map.regions.size(); ++id) {
            if (!matches(map,id)) {
                std::cerr << "Contour mismatch for mask " << bits << " region " << id << '\n';
                return 1;
            }
        }
    }
    options.cornerThreshold = -1;
    try {
        freej_image::analyze(image,options);
        return 1;
    } catch (const std::invalid_argument &) {
        return 0;
    }
}
