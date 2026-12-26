#include <SDL3/SDL.h>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace {
void require(bool ok, const char *why) {
    if (!ok) throw std::runtime_error(why);
}
using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;
struct Tile {
    int w, h, pitch;
    std::vector<unsigned char> bytes;
    Surface surface;
    Tile(int width, int height, int padding) : w(width), h(height),
        pitch(width * 4 + padding), bytes(pitch * height, 0xa7),
        surface(SDL_CreateSurfaceFrom(w, h, SDL_PIXELFORMAT_BGRA32,
                                     bytes.data(), pitch), SDL_DestroySurface) {
        require(bool(surface), "create BGRA surface");
    }
    void padding() const {
        for (int y = 0; y < h; ++y)
            for (int x = w * 4; x < pitch; ++x)
                require(bytes[y * pitch + x] == 0xa7, "row padding changed");
    }
    void emit(std::ostream &out) const {
        const char *hex = "0123456789abcdef";
        for (int y = 0; y < h; ++y) for (int x = 0; x < w * 4; ++x) {
            unsigned char b = bytes[y * pitch + x];
            out << hex[b >> 4] << hex[b & 15];
        }
        out << '\n';
    }
};
void run(const char *path, bool mutate) {
    // Frozen unsigned LCG: neither standard-library RNG nor wall clock is used.
    Uint32 seed = 0x5eed1234;
    constexpr int frames = 8;
    Tile canvas(9, 7, 12), movie(5, 3, 8), overlay(3, 5, 4);
    std::ofstream out(path, std::ios::binary);
    require(bool(out), "open capture");
    out << "BGRA8 " << canvas.w << ' ' << canvas.h << ' ' << canvas.pitch
        << ' ' << frames << ' ' << seed << '\n';
    for (Tile *tile : {&movie, &overlay}) {
        for (int y = 0; y < tile->h; ++y) for (int x = 0; x < tile->w; ++x) {
            auto *p = tile->bytes.data() + y * tile->pitch + x * 4;
            for (int c = 0; c < 3; ++c) {
                seed = seed * 1664525u + 1013904223u;
                p[c] = seed >> 24;
            }
            constexpr unsigned char alpha[] = {0, 1, 127, 254, 255};
            p[3] = alpha[(y * tile->w + x) % 5];
        }
        out << "input " << tile->w << ' ' << tile->h << ' ' << tile->pitch << ' ';
        tile->emit(out);
    }
    require(SDL_SetSurfaceBlendMode(movie.surface.get(), SDL_BLENDMODE_NONE), "copy mode");
    require(SDL_SetSurfaceBlendMode(overlay.surface.get(), SDL_BLENDMODE_BLEND), "alpha mode");
    for (int frame = 0; frame < frames; ++frame) {
        require(SDL_FillSurfaceRect(canvas.surface.get(), nullptr,
                SDL_MapSurfaceRGBA(canvas.surface.get(), 19, 43, 71, 255)), "clear");
        SDL_Rect base{frame % 3 - 1, frame % 2, 7, 5};
        require(SDL_BlitSurfaceScaled(movie.surface.get(), nullptr, canvas.surface.get(),
                &base, SDL_SCALEMODE_NEAREST), "movie blit");
        SDL_Rect top{frame - 2, 2 - frame % 3, 3, 5};
        require(SDL_BlitSurface(overlay.surface.get(), nullptr, canvas.surface.get(), &top), "overlay blit");
        canvas.padding(); movie.padding(); overlay.padding();
        // A single visible green-channel bit, after rendering, tests the comparator.
        if (mutate && frame == 3) canvas.bytes[canvas.pitch + 2 * 4 + 1] ^= 1;
        out << "frame " << frame << ' ';
        canvas.emit(out);
    }
    out.close();
    require(bool(out), "write capture");
}
}
int main(int argc, char **argv) {
    try {
        require(argc == 2 || (argc == 3 && std::strcmp(argv[2], "--mutate") == 0),
                "usage: gpu-reference-driver capture.txt [--mutate]");
        require(SDL_Init(0), "initialize CPU-only SDL");
        run(argv[1], argc == 3);
        SDL_Quit();
        return 0;
    } catch (const std::exception &error) {
        std::fprintf(stderr, "gpu-reference: %s (%s)\n", error.what(), SDL_GetError());
        SDL_Quit();
        return 1;
    }
}
