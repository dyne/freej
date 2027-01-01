// SPDX-License-Identifier: GPL-3.0-or-later
#include "gpu/rgb_to_nv12.h"
#include "media/h264_writer.h"
#include <SDL3/SDL.h>
#include <cmath>
#include <cstring>
#include <random>

namespace {
using freej_gpu::Nv12Converter;
using freej_gpu::Nv12Layout;
using Color = std::array<double, 3>;
using Rgb = std::vector<Uint8>;

void require(bool ok, const char *description)
{
    if (!ok) throw std::runtime_error(description);
}

template<typename T, void (*Release)(SDL_GPUDevice *, T *)>
auto owned(SDL_GPUDevice *device, T *object)
{
    auto release = [device](T *value) { Release(device, value); };
    return std::unique_ptr<T, decltype(release)>(object, release);
}

Color pixel(const Rgb &rgba, const Nv12Layout &layout, unsigned x, unsigned y)
{
    const auto *p = &rgba[(y * layout.width + x) * 4];
    return {double(p[0]), double(p[1]), double(p[2])};
}

double cubic(double distance)
{
    constexpr double c = 0.6;
    return distance < 1 ? ((2 - c) * distance + c - 3) * distance * distance + 1
                        : -c * (distance - 1) * (distance - 2) * (distance - 2);
}

double luma(const Color &rgb)
{
    return 0.2126 * rgb[0] + 0.7152 * rgb[1] + 0.0722 * rgb[2];
}

Uint8 code(double value)
{
    return Uint8(std::clamp(std::floor(value + 0.5), 0.0, 255.0));
}

std::vector<Uint8> oracle(const Rgb &rgba, const Nv12Layout &layout)
{
    std::vector<Uint8> result(layout.bytes());
    for (unsigned y = 0; y < layout.height; ++y) {
        for (unsigned x = 0; x < layout.width; ++x)
            result[y * layout.stride + x] = code(16 + 219 * luma(pixel(rgba, layout, x, y)) / 255);
    }
    for (int y = 0; y < int(layout.height); y += 2) {
        for (unsigned x = 0; x < layout.width; x += 2) {
            double u = 0, v = 0;
            for (int row = y - 3; row <= y + 4; ++row) {
                double weight = cubic(std::abs(row - y - 0.5) / 2) / 4;
                for (unsigned col = x; col < x + 2; ++col) {
                    auto rgb = pixel(rgba, layout, col, std::clamp(row, 0, int(layout.height) - 1));
                    const double y709 = luma(rgb);
                    u += weight * (rgb[2] - y709) / (1 - 0.0722);
                    v += weight * (rgb[0] - y709) / (1 - 0.2126);
                }
            }
            const auto offset = layout.uv_offset() + y / 2 * layout.stride + x;
            result[offset] = code(128 + 112 * u / 255);
            result[offset + 1] = code(128 + 112 * v / 255);
        }
    }
    return result;
}

std::vector<Uint8> cpu(const Rgb &rgba, const Nv12Layout &layout)
{
    using namespace freej_media;
    AVCodecContext codec{};
    codec.width = layout.width;
    codec.height = layout.height;
    detail::H264Converter converter(codec);
    auto &frame = converter.prepare({H264PixelFormat::rgba, H264Color::bt709_full_rgb,
        codec.width, codec.height, {H264Plane{rgba, codec.width * 4}, {}}});
    std::vector<Uint8> result(layout.bytes());
    for (unsigned i = 0; i < 2; ++i) {
        auto *plane = result.data() + (i ? layout.uv_offset() : 0);
        for (unsigned y = 0; y < layout.height / (i + 1); ++y)
            std::copy_n(frame.data[i] + y * frame.linesize[i], layout.width, plane + y * layout.stride);
    }
    return result;
}

std::vector<Uint8> convert(SDL_GPUDevice *device, const Nv12Converter &converter,
                           const Rgb &rgba, const Nv12Layout &layout)
{
    SDL_GPUTextureCreateInfo texture_info{};
    texture_info.type = SDL_GPU_TEXTURETYPE_2D;
    texture_info.format = SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    texture_info.usage = SDL_GPU_TEXTUREUSAGE_SAMPLER | SDL_GPU_TEXTUREUSAGE_COLOR_TARGET;
    texture_info.width = layout.width;
    texture_info.height = layout.height;
    texture_info.layer_count_or_depth = texture_info.num_levels = 1;
    auto texture = owned<SDL_GPUTexture, SDL_ReleaseGPUTexture>(device, SDL_CreateGPUTexture(device, &texture_info));

    const SDL_GPUTransferBufferCreateInfo upload_info{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD, Uint32(rgba.size()), 0};
    auto upload = owned<SDL_GPUTransferBuffer, SDL_ReleaseGPUTransferBuffer>(device,
        SDL_CreateGPUTransferBuffer(device, &upload_info));
    const SDL_GPUTransferBufferCreateInfo download_info{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, layout.bytes(), 0};
    auto download = owned<SDL_GPUTransferBuffer, SDL_ReleaseGPUTransferBuffer>(device,
        SDL_CreateGPUTransferBuffer(device, &download_info));
    const SDL_GPUBufferCreateInfo storage_info{SDL_GPU_BUFFERUSAGE_COMPUTE_STORAGE_WRITE, layout.bytes(), 0};
    auto storage = owned<SDL_GPUBuffer, SDL_ReleaseGPUBuffer>(device, SDL_CreateGPUBuffer(device, &storage_info));
    require(texture && upload && download && storage, SDL_GetError());

    void *mapped = SDL_MapGPUTransferBuffer(device, upload.get(), false);
    require(mapped, SDL_GetError());
    std::memcpy(mapped, rgba.data(), rgba.size());
    SDL_UnmapGPUTransferBuffer(device, upload.get());
    std::unique_ptr<SDL_GPUCommandBuffer, decltype(&SDL_CancelGPUCommandBuffer)> command(
        SDL_AcquireGPUCommandBuffer(device), SDL_CancelGPUCommandBuffer);
    require(bool(command), SDL_GetError());
    auto *copy = SDL_BeginGPUCopyPass(command.get());
    require(copy, SDL_GetError());
    const SDL_GPUTextureTransferInfo source{upload.get(), 0, layout.width, layout.height};
    const SDL_GPUTextureRegion target{texture.get(), 0, 0, 0, 0, 0, layout.width, layout.height, 1};
    SDL_UploadToGPUTexture(copy, &source, &target, false);
    SDL_EndGPUCopyPass(copy);

    auto invalid = layout;
    ++invalid.stride;
    require(!converter.record(command.get(), texture.get(), storage.get(), download.get(), invalid),
            "accepted a misaligned stride");
    require(converter.record(command.get(), texture.get(), storage.get(), download.get(), layout), SDL_GetError());
    auto fence = owned<SDL_GPUFence, SDL_ReleaseGPUFence>(device, SDL_SubmitGPUCommandBufferAndAcquireFence(command.release()));
    auto *completion = fence.get();
    require(completion && SDL_WaitForGPUFences(device, true, &completion, 1), SDL_GetError());
    std::vector<Uint8> output(layout.bytes());
    mapped = SDL_MapGPUTransferBuffer(device, download.get(), false);
    require(mapped, SDL_GetError());
    std::memcpy(output.data(), mapped, output.size());
    SDL_UnmapGPUTransferBuffer(device, download.get());
    return output;
}

unsigned max_delta(const std::vector<Uint8> &actual, const std::vector<Uint8> &reference)
{
    unsigned maximum = 0;
    for (std::size_t i = 0; i < actual.size(); ++i)
        maximum = std::max(maximum, unsigned(std::abs(actual[i] - reference[i])));
    return maximum;
}

#ifdef FREEJ_H264_VAAPI
void check_upload(const std::vector<Uint8> &actual, const Nv12Layout &layout)
{
    using namespace freej_media;
    CodecContext codec(avcodec_alloc_context3(nullptr));
    require(bool(codec), "sample upload fixture codec allocation");
    codec->width = layout.width;
    codec->height = layout.height;
    codec->colorspace = AVCOL_SPC_BT709;
    codec->color_range = AVCOL_RANGE_MPEG;
    codec->color_primaries = AVCOL_PRI_BT709;
    codec->color_trc = AVCOL_TRC_BT709;
    codec->hw_frames_ctx = av_buffer_alloc(sizeof(Nv12Layout));
    require(codec->hw_frames_ctx, "sample upload fixture provider allocation");
    std::memcpy(codec->hw_frames_ctx->data, &layout, sizeof(layout));

    detail::H264Converter converter(*codec);
    const std::span<const Uint8> bytes(actual);
    const int stride = layout.stride;
    auto &source = converter.prepare({H264PixelFormat::nv12, H264Color::bt709_limited_yuv,
        codec->width, codec->height, {H264Plane{bytes.first(layout.uv_offset()), stride},
                                     H264Plane{bytes.subspan(layout.uv_offset()), stride}}});
    source.pts = 40;
    source.duration = 40;
    auto acquire = [](AVBufferRef *buffer, AVFrame *frame, int) {
        Nv12Layout size{};
        std::memcpy(&size, buffer->data, sizeof(size));
        frame->width = size.width;
        frame->height = size.height;
        frame->format = AV_PIX_FMT_NV12;
        return av_frame_get_buffer(frame, 64);
    };
    auto transfer = [](AVFrame *destination, const AVFrame *input, int) {
        return av_frame_copy(destination, input);
    };
    const auto upload = detail::upload_vaapi_frame(*codec, source, acquire, transfer);
    require(upload.bytes == layout.logical_bytes() && upload.frame->pts == 40 &&
            upload.frame->duration == 40 && upload.frame->color_range == AVCOL_RANGE_MPEG &&
            upload.frame->colorspace == AVCOL_SPC_BT709 && upload.frame->color_primaries == AVCOL_PRI_BT709 &&
            upload.frame->color_trc == AVCOL_TRC_BT709, "simulated VA-API upload lost layout or metadata");
    for (unsigned plane = 0; plane < 2; ++plane) {
        auto *input = actual.data() + (plane ? layout.uv_offset() : 0);
        for (unsigned y = 0; y < layout.height / (plane + 1); ++y)
            require(std::equal(input + y * layout.stride, input + y * layout.stride + layout.width,
                               upload.frame->data[plane] + y * upload.frame->linesize[plane]),
                    "simulated VA-API transfer changed the active NV12 samples");
    }
    std::cout << "VA-API surface-provider fixture: uploaded " << upload.bytes
              << " active bytes from padded GPU readback\n";
}
#endif

void fixture(SDL_GPUDevice *device, const Nv12Converter &converter, unsigned width, unsigned height, unsigned pattern)
{
    auto layout = *freej_gpu::nv12_layout(width, height);
    Rgb rgba(width * height * 4);
    constexpr std::array<std::array<Uint8, 3>, 6> palette{{
        {255,0,0}, {0,255,0}, {0,0,255}, {0,255,255}, {255,0,255}, {255,255,0}}};
    std::mt19937 random(5609);
    for (unsigned y = 0; y < height; ++y) {
        for (unsigned x = 0; x < width; ++x) {
            auto *p = &rgba[(y * width + x) * 4];
            if (pattern == 0) {
                const Uint8 grey = std::min(y * width + x, 255u);
                std::fill_n(p, 3, grey);
            } else if (pattern == 1) {
                std::copy_n(palette[(x / 8) % palette.size()].data(), 3, p);
            } else if (pattern == 2) {
                std::copy_n(palette[(x + 2 * y + x / 2 + y / 2) % palette.size()].data(), 3, p);
            } else {
                for (unsigned c = 0; c < 3; ++c) p[c] = Uint8(random());
            }
            p[3] = Uint8(random());
        }
    }
    auto expected = oracle(rgba, layout);
    auto existing = cpu(rgba, layout);
    auto actual = convert(device, converter, rgba, layout);
    const auto oracle_delta = max_delta(actual, expected);
    const auto cpu_delta = max_delta(actual, existing);
    std::cout << width << 'x' << height << " pattern=" << pattern << " logical=" << layout.logical_bytes()
              << " transferred=" << layout.bytes() << " oracle_delta=" << oracle_delta
              << " cpu_delta=" << cpu_delta << '\n';
    require(oracle_delta <= 1, "GPU plane differs from independent BT.709 oracle");
    require(cpu_delta <= 1, "GPU plane differs from L6 RGB conversion");
    for (unsigned y = 0; y < height + height / 2; ++y) {
        const auto padding = actual.begin() + y * layout.stride + width;
        require(std::all_of(padding, padding + layout.stride - width, [](Uint8 v) { return !v; }),
                "readback row padding is nonzero");
    }
    if (pattern == 0) {
        require(actual[0] == 16 && actual[layout.uv_offset() - 1] == 235, "incorrect black or white code");
        require(actual[layout.uv_offset()] == 128 && actual.back() == 128, "incorrect neutral chroma");
        auto full_range = expected;
        full_range[0] = 0;
        full_range[layout.uv_offset() - 1] = 255;
        require(max_delta(actual, full_range) > 1, "wrong range passed the oracle");
    }
    if (pattern == 1) {
        auto swapped = actual;
        for (unsigned y = 0; y < height / 2; ++y)
            for (unsigned x = 0; x < width; x += 2) {
                const auto offset = layout.uv_offset() + y * layout.stride + x;
                std::swap(swapped[offset], swapped[offset + 1]);
            }
        require(max_delta(swapped, expected) > 1, "swapped UV passed the oracle");
#ifdef FREEJ_H264_VAAPI
        check_upload(actual, layout);
#endif
    }
}
}

int main() try {
    using freej_gpu::nv12_layout;
    require(!nv12_layout(0, 12) && !nv12_layout(3, 12) && !nv12_layout(4, 13) &&
            !nv12_layout(4, 10) && !nv12_layout(8194, 12) && !nv12_layout(12, 8194),
            "invalid geometry admitted");
    const auto maximum = nv12_layout(8192, 8192);
    require(maximum && maximum->bytes() == 100663296, "maximum layout byte count");
    if (const char *icd = SDL_getenv("FREEJ_GPU_TEST_ICD"); icd && *icd) {
        SDL_setenv_unsafe("VK_DRIVER_FILES", icd, 1);
        SDL_setenv_unsafe("VK_ICD_FILENAMES", icd, 1);
    }
    SDL_SetHint(SDL_HINT_VIDEO_DRIVER, "offscreen");
    const bool ready = SDL_Init(SDL_INIT_VIDEO);
    const auto properties = SDL_CreateProperties();
    require(properties && SDL_SetStringProperty(properties, SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING, "vulkan") &&
            SDL_SetBooleanProperty(properties, SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN, true) &&
            SDL_SetBooleanProperty(properties, SDL_PROP_GPU_DEVICE_CREATE_VULKAN_REQUIRE_HARDWARE_ACCELERATION_BOOLEAN, false),
            SDL_GetError());
    const std::unique_ptr<SDL_GPUDevice, decltype(&SDL_DestroyGPUDevice)> device(
        ready ? SDL_CreateGPUDeviceWithProperties(properties) : nullptr, SDL_DestroyGPUDevice);
    SDL_DestroyProperties(properties);
    if (!device) {
        std::cerr << "Vulkan unavailable: " << SDL_GetError() << '\n';
        return SDL_getenv("FREEJ_GPU_TEST_ICD") ? 1 : 77;
    }
    require(!Nv12Converter::supports(device.get(), SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM_SRGB) &&
            !Nv12Converter::supports(device.get(), SDL_GPU_TEXTUREFORMAT_B8G8R8A8_UNORM),
            "unsupported RGBA layout admitted");
    const Nv12Converter converter(device.get());
    require(bool(converter), SDL_GetError());
    fixture(device.get(), converter, 64, 16, 0);
    fixture(device.get(), converter, 66, 18, 1);
    fixture(device.get(), converter, 34, 12, 2);
    fixture(device.get(), converter, 68, 30, 3);
    fixture(device.get(), converter, 2, 14, 3);
    return 0;
} catch (const std::exception &error) {
    std::cerr << error.what() << '\n';
    return 1;
}
