#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>
#include <SDL3_image/SDL_image.h>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/avutil.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

#include <array>
#include <cstdint>
#include <fstream>
#include <iostream>
#include <memory>
#include <string_view>

namespace {
// 2x2, 8-bit RGBA PNG. Rows are red/green and blue/(17,34,51),
// with alpha 255/128/0/64. No color profile or gamma metadata.
constexpr unsigned char png[] = {
    0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a,0x00,0x00,0x00,0x0d,
    0x49,0x48,0x44,0x52,0x00,0x00,0x00,0x02,0x00,0x00,0x00,0x02,
    0x08,0x06,0x00,0x00,0x00,0x72,0xb6,0x0d,0x24,0x00,0x00,0x00,
    0x16,0x49,0x44,0x41,0x54,0x78,0x9c,0x63,0xf8,0xcf,0xc0,0xf0,
    0x1f,0x08,0x1b,0x18,0x40,0xb4,0xa0,0x92,0xb1,0x03,0x00,0x37,
    0x31,0x05,0x23,0xfe,0x43,0x59,0xaf,0x00,0x00,0x00,0x00,0x49,
    0x45,0x4e,0x44,0xae,0x42,0x60,0x82
};
constexpr std::array<unsigned char, 16> expected{
    255,0,0,255, 0,255,0,128, 0,0,255,0, 17,34,51,64
};

bool version(const char *name, unsigned runtime, unsigned headers, unsigned minimum) {
    std::cout << name << " headers=" << headers << " runtime=" << runtime << '\n';
    if (runtime < minimum || (runtime >> 16) != (headers >> 16)) {
        std::cerr << name << ": runtime is below the floor or has a different major ABI\n";
        return false;
    }
    return true;
}
}

int main(int argc, char **argv) {
    if (argc != 2) {
        std::cerr << "usage: windows-libraries OUTPUT.png\n";
        return 1;
    }
    if (!version("avformat", avformat_version(), LIBAVFORMAT_VERSION_INT, AV_VERSION_INT(61,7,100)) ||
        !version("avcodec", avcodec_version(), LIBAVCODEC_VERSION_INT, AV_VERSION_INT(61,19,100)) ||
        !version("avutil", avutil_version(), LIBAVUTIL_VERSION_INT, AV_VERSION_INT(59,39,100)) ||
        !version("swscale", swscale_version(), LIBSWSCALE_VERSION_INT, AV_VERSION_INT(8,3,100)) ||
        !version("swresample", swresample_version(), LIBSWRESAMPLE_VERSION_INT, AV_VERSION_INT(5,3,100)))
        return 1;
    std::cout << "FFmpeg " << av_version_info() << ", SDL " << SDL_GetVersion()
              << ", SDL_image " << IMG_Version() << '\n';
    if (SDL_GetVersion() < SDL_VERSIONNUM(3,4,20) ||
        IMG_Version() < SDL_VERSIONNUM(3,4,8)) {
        std::cerr << "SDL or SDL_image runtime is below the required floor\n";
        return 1;
    }
    SDL_SetMainReady();
    struct Quit { ~Quit() { SDL_Quit(); } } quit;
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO)) {
        std::cerr << "SDL video/audio initialization: " << SDL_GetError() << '\n';
        return 1;
    }
    const char *video = SDL_GetCurrentVideoDriver();
    const char *audio = SDL_GetCurrentAudioDriver();
    if (!video || !audio || std::string_view(video) != "dummy" ||
        std::string_view(audio) != "dummy") {
        std::cerr << "Expected dummy SDL drivers, got video=" << (video ? video : "null")
                  << " audio=" << (audio ? audio : "null") << '\n';
        return 1;
    }
    const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, 48000};
    const auto device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec);
    if (!device) {
        std::cerr << "SDL dummy audio device: " << SDL_GetError() << '\n';
        return 1;
    }
    SDL_CloseAudioDevice(device);
    std::ofstream file(argv[1], std::ios::binary);
    file.write(reinterpret_cast<const char *>(png), sizeof(png));
    file.close();
    if (!file) {
        std::cerr << "Could not write PNG fixture: " << argv[1] << '\n';
        return 1;
    }
    using Surface = std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)>;
    Surface loaded(IMG_Load(argv[1]), SDL_DestroySurface);
    if (!loaded) {
        std::cerr << "Load RGBA PNG: " << SDL_GetError() << '\n';
        return 1;
    }
    Surface rgba(SDL_ConvertSurface(loaded.get(), SDL_PIXELFORMAT_RGBA32), SDL_DestroySurface);
    if (!rgba || rgba->w != 2 || rgba->h != 2) {
        std::cerr << "Convert PNG to 2x2 RGBA: " << SDL_GetError() << '\n';
        return 1;
    }
    if (!SDL_LockSurface(rgba.get())) {
        std::cerr << "Lock PNG: " << SDL_GetError() << '\n';
        return 1;
    }
    bool matches = true;
    for (int y = 0; y < 2; ++y) {
        const auto *row = static_cast<const unsigned char *>(rgba->pixels) + y * rgba->pitch;
        for (int x = 0; x < 8; ++x)
            matches = matches && row[x] == expected[y * 8 + x];
    }
    SDL_UnlockSurface(rgba.get());
    if (!matches) {
        std::cerr << "PNG pixels or alpha differ from the known RGBA fixture\n";
        return 1;
    }
    std::cout << "SDL video/audio initialized; all four PNG RGBA pixels match\n";
    return 0;
}
