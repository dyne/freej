#pragma once
#include <layer.h>
#include "engine/frame_storage.h"
#include "editor/json.h"
#include <stdexcept>
#include <string>
#include <vector>

namespace freej_gpu_test {
using freej_edit::Json;
using freej_engine::FrameAccess;
void require(bool ok, const char *why) { if (!ok) throw std::runtime_error(why); }
std::string pixels(const void *data, int w, int h, int stride) {
    std::string out;
    const auto *p = static_cast<const unsigned char *>(data);
    constexpr char hex[] = "0123456789abcdef";
    for (int y = 0; y < h; ++y) for (int x = 0; x < w * 4; ++x) {
        unsigned b = p[y * stride + x];
        out += hex[b >> 4]; out += hex[b & 15];
    }
    return out;
}
struct Tile : Layer {
    int id, input_stride;
    bool opaque;
    std::vector<std::uint32_t> input;
    Tile(int n, int w, int h, bool movie) : id(n), input_stride((w + 2) * 4),
        opaque(movie), input((w + 2) * h, 0x19a7c35e) {
        geo.init(w, h, 32); opened = true;
        set_name(("replay-" + std::to_string(id)).c_str());
    }
    void *feed() override { return input.data(); }
    void publish(int tick) {
        for (unsigned y = 0; y < geo.h; ++y) for (unsigned x = 0; x < geo.w; ++x) {
            unsigned b = (id * 59 + x * 37 + y * 13 + tick * 17) & 255;
            unsigned g = (id * 23 + x * 7 + y * 71 + tick * 3) & 255;
            unsigned r = (id * 101 + x * 19 + y * 11 + tick * 29) & 255;
            constexpr unsigned alpha[] = {0, 1, 127, 254, 255};
            unsigned a = opaque ? 255 : alpha[(x + y * geo.w + id) % 5];
            // Caption is a generated raster glyph, with transparent holes.
            if (id == 3 && (x == 1 || y == 1)) a = 0;
            input[y * (input_stride / 4) + x] = b | (g << 8) | (r << 16) | (a << 24);
        }
        geo.bytewidth = input_stride;
        publish_frame(input.data());
        const auto lease = FrameAccess::layer(*this);
        require(bool(lease), "publish synthetic source");
        // FrameStore packs immutable publications; drawing uses that actual pitch.
        geo.bytewidth = lease->layout.stride_bytes;
        for (unsigned y = 0; y < geo.h; ++y) for (int x = geo.w; x < input_stride / 4; ++x)
            require(input[y * (input_stride / 4) + x] == 0x19a7c35e, "input padding changed");
    }
    Json describe() const {
        return Json::Object{{"id",id},{"width",int(geo.w)},{"height",int(geo.h)},
            {"input_stride",input_stride},{"published_stride",int(geo.bytewidth)},
            {"pixels",pixels(input.data(),geo.w,geo.h,input_stride)}};
    }
};

}
