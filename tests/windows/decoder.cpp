#include "movie_decoder.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <limits>
#include <string>
#include <thread>

namespace {
std::string utf8(const std::filesystem::path &path) {
    const auto bytes = path.u8string();
    return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
}

bool decode(freej_media::MovieDecoder &decoder, const std::filesystem::path &path) {
    const auto name = utf8(path);
    if (!decoder.open(name.c_str())) {
        std::cerr << "open " << name << ": " << decoder.last_error() << '\n';
        return false;
    }
    if (decoder.width() <= 0 || decoder.height() <= 0 || decoder.channels() <= 0 ||
        decoder.output_sample_rate() <= 0) {
        std::cerr << "Fixture must provide positive video geometry and audio format\n";
        return false;
    }
    const auto pixels = static_cast<std::size_t>(decoder.width()) * decoder.height();
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(45);
    std::int64_t last_video = std::numeric_limits<std::int64_t>::min();
    std::int64_t last_audio = std::numeric_limits<std::int64_t>::min();
    std::size_t pictures = 0, samples = 0;
    bool video_advanced = false, audio_advanced = false;
    freej_media::MovieDecoder::Frame frame;
    using Result = freej_media::MovieDecoder::Result;
    while (std::chrono::steady_clock::now() < deadline) {
        switch (decoder.next(frame)) {
        case Result::video:
            if (frame.pixels.size() != pixels || frame.timestamp < last_video) {
                std::cerr << "Unexpected picture size or backward video timestamp\n";
                return false;
            }
            video_advanced |= pictures > 0 && frame.timestamp > last_video;
            last_video = frame.timestamp;
            ++pictures;
            break;
        case Result::audio:
            if (frame.samples.empty() || frame.timestamp < last_audio ||
                frame.samples.size() % decoder.channels() != 0) {
                std::cerr << "Empty/incomplete audio frame or backward audio timestamp\n";
                return false;
            }
            audio_advanced |= samples > 0 && frame.timestamp > last_audio;
            last_audio = frame.timestamp;
            samples += frame.samples.size();
            break;
        case Result::again:
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
            break;
        case Result::error:
            std::cerr << "decode " << name << ": " << decoder.last_error() << '\n';
            return false;
        case Result::end:
            if (pictures < 2 || samples == 0 || !video_advanced || !audio_advanced) {
                std::cerr << "EOF before advancing video and nonempty advancing audio\n";
                return false;
            }
            std::cout << name << ": " << pictures << " pictures, " << samples
                      << " audio samples, advancing timestamps, EOF\n";
            return true;
        }
    }
    std::cerr << "Decode timeout: " << name << '\n';
    return false;
}
}

int wmain(int argc, wchar_t **argv) {
    if (argc != 3) {
        std::cerr << "usage: windows-decoder SOURCE.mov SCRATCH_DIRECTORY\n";
        return 1;
    }
    try {
        const auto source = std::filesystem::path(argv[1]);
        const auto scratch = std::filesystem::path(argv[2]);
        const auto directory = scratch / std::filesystem::path(u"Unicode \u00e9 \u65e5\u672c spaces");
        std::filesystem::create_directories(directory);
        const auto unicode = directory / std::filesystem::path(u"interview \u00e9.mov");
        std::filesystem::copy_file(source, unicode, std::filesystem::copy_options::overwrite_existing);
        freej_media::MovieDecoder decoder;
        const auto missing = utf8(directory / "missing.mov");
        if (decoder.open(missing.c_str()) || decoder.last_error().empty()) {
            std::cerr << "Missing input must fail with a useful diagnostic\n";
            return 1;
        }
        std::cout << "Missing-file diagnostic: " << decoder.last_error() << '\n';
        if (!decode(decoder, source) || !decode(decoder, unicode))
            return 1;
        return 0;
    } catch (const std::exception &error) {
        std::cerr << "Fixture setup: " << error.what() << '\n';
        return 1;
    }
}
