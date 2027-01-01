// SPDX-License-Identifier: GPL-3.0-or-later
#include "editor/render.h"
#include "media/h264_writer.h"
#include "show_export.h"
#include <SDL3/SDL.h>
#include <fstream>

namespace {
using namespace freej_media;
constexpr int width = 128, height = 32, pitch = width * 4 + 80, count = 17;
constexpr std::array<std::array<std::uint8_t, 3>, 8> bars{{
    {255,255,255}, {255,255,0}, {0,255,255}, {0,255,0},
    {255,0,255}, {255,0,0}, {0,0,255}, {0,0,0}
}};
const H264Settings settings{width, height, {30000, 1001}, {1001, 30000}, false};

void require(bool condition, const char *description) {
  if (!condition) throw std::runtime_error(description);
}

void fill(std::span<std::uint8_t> bytes, H264PixelFormat format, int n) {
  for (int y = 0; y < height; ++y) for (int x = 0; x < width; ++x) {
    auto pixel = bytes.subspan(y * pitch + x * 4, 4);
    auto [r, g, b] = bars[(x / 16 + n) % bars.size()];
    if (format == H264PixelFormat::bgr0) std::swap(r, b);
    pixel[0] = r;
    pixel[1] = g;
    pixel[2] = b;
    pixel[3] = 211;
  }
}

H264Picture packed(H264PixelFormat format, std::span<const std::uint8_t> data) {
  return {format, H264Color::bt709_full_rgb, width, height, {H264Plane{data, pitch}, {}}};
}

std::vector<std::uint8_t> samples(const AVFrame &frame) {
  std::vector<std::uint8_t> bytes;
  for (unsigned plane = 0; plane < 2; ++plane)
    for (int y = 0; y < frame.height / (plane ? 2 : 1); ++y) {
      const auto *row = frame.data[plane] + y * frame.linesize[plane];
      bytes.insert(bytes.end(), row, row + frame.width);
    }
  return bytes;
}

void verify_converter(const std::filesystem::path &root) {
  AVCodecContext codec{};
  codec.width = width;
  codec.height = height;
  codec.pix_fmt = AV_PIX_FMT_NV12;
  codec.color_range = AVCOL_RANGE_MPEG;
  codec.colorspace = AVCOL_SPC_BT709;
  codec.color_primaries = AVCOL_PRI_BT709;
  codec.color_trc = AVCOL_TRC_BT709;
  detail::H264Converter converter(codec);
  std::vector<std::uint8_t> rgb(pitch * height, 0x7d);
  fill(rgb, H264PixelFormat::bgr0, 0);
  auto &frame = converter.prepare(packed(H264PixelFormat::bgr0,rgb));
  require(frame.color_range == AVCOL_RANGE_MPEG && frame.colorspace == AVCOL_SPC_BT709 &&
      frame.color_primaries == AVCOL_PRI_BT709 && frame.color_trc == AVCOL_TRC_BT709,
      "converted frame lost colour metadata");
  auto expected = samples(frame);
  fill(rgb, H264PixelFormat::rgba, 0);
  // The shortened span also exercises the converter's safe tight-input path.
  rgb.resize((height - 1) * pitch + width * 4);
  require(samples(converter.prepare(packed(H264PixelFormat::rgba,rgb))) == expected,
      "padded packed RGB formats disagree");

  constexpr int plane_stride = width + 15;
  std::vector<std::uint8_t> y(plane_stride * height, 0x19), uv(plane_stride * height / 2, 0x71);
  for (int row = 0; row < height; ++row)
    std::copy_n(expected.data() + row * width, width, y.data() + row * plane_stride);
  for (int row = 0; row < height / 2; ++row)
    std::copy_n(expected.data() + (height + row) * width, width, uv.data() + row * plane_stride);
  H264Picture nv12{H264PixelFormat::nv12, H264Color::bt709_limited_yuv, width, height,
                   {H264Plane{y, plane_stride}, H264Plane{uv, plane_stride}}};
  auto &imported = converter.prepare(nv12);
  y[0] = uv[0] = 0;
  require(samples(imported) == expected, "strided NV12 was rescaled or retained borrowed planes");
  nv12.color = H264Color::bt709_full_rgb;
  bool rejected = false;
  try { converter.prepare(nv12); } catch (const std::invalid_argument &) { rejected = true; }
  require(rejected, "NV12 with incorrect range was accepted");
  nv12.color = H264Color::bt709_limited_yuv;
  nv12.planes[1].bytes = nv12.planes[1].bytes.first(width - 1);
  rejected = false;
  try { converter.prepare(nv12); } catch (const std::invalid_argument &) { rejected = true; }
  require(rejected, "short UV plane was accepted");
  std::ofstream file(root / "preencode.nv12", std::ios::binary);
  file.write(reinterpret_cast<const char *>(expected.data()), expected.size());
  require(bool(file), "failed to record pre-encode samples");
}

freej_show::ShowExport show_options(const std::filesystem::path &path, bool h264) {
  return {.destination=path, .width=width, .height=height, .fps_num=settings.fps.num,
          .fps_den=settings.fps.den, .h264=h264};
}

void write_show(const std::filesystem::path &file, bool h264, bool finish) {
  freej_show::ShowWriter writer(show_options(file,h264));
  std::vector<std::uint8_t> data(pitch * height, 0x37);
  std::unique_ptr<SDL_Surface, decltype(&SDL_DestroySurface)> canvas(
      SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGBA32, data.data(), pitch), SDL_DestroySurface);
  require(bool(canvas), "failed to create padded show surface");
  for (int n = 0; n < count; ++n) {
    fill(data,H264PixelFormat::rgba,n);
    writer.write(*canvas,n);
  }
  if (finish) writer.finish();
}

void verify_delay() {
  auto encoder = open_h264(settings);
  detail::H264Converter converter(*encoder);
  std::vector<std::uint8_t> rgb(pitch * height);
  fill(rgb,H264PixelFormat::rgba,0);
  auto &frame = converter.prepare(packed(H264PixelFormat::rgba,rgb));
  frame.pts = 0;
  frame.duration = 1;
  std::unique_ptr<AVPacket,detail::H264Deleter<AVPacket,av_packet_free>> packet(av_packet_alloc());
  require(bool(packet), "failed to allocate packet");
  require(avcodec_send_frame(encoder.get(),&frame) == 0 &&
      avcodec_receive_packet(encoder.get(),packet.get()) == AVERROR(EAGAIN),
      "libx264 fixture did not actually delay its first packet");
  require(avcodec_send_frame(encoder.get(),nullptr) == 0 &&
      avcodec_receive_packet(encoder.get(),packet.get()) == 0 && packet->pts == 0,
      "delayed test packet did not arrive during drain");
}

void cancelled_edit(const std::filesystem::path &path, const std::filesystem::path &destination) {
  auto project=freej_edit::load_project(path);
  project.select_layout(std::nullopt);
  unsigned pending_checks = 0;
  auto cancelled = [&] {
    for (const auto &entry : std::filesystem::directory_iterator(destination.parent_path())) {
      if (entry.path().filename().string().starts_with(".cancelled.mkv.freej-"))
        return ++pending_checks >= 4;
    }
    return false;
  };
  bool interrupted = false;
  try { freej_edit::render(project,destination,cancelled,freej_edit::DeliveryPreset::h264); }
  catch (const freej_edit::Error &error) { interrupted = error.code == "interrupted"; }
  require(interrupted && pending_checks >= 4, "did not interrupt a staged H.264 edit");
}
}

int main(int argc, char **argv) try {
  if (argc == 3 && std::string_view(argv[1]) == "--vaapi") {
    write_show(argv[2], true, true);
    return 0;
  }
  if (argc == 3) {
    cancelled_edit(argv[1],argv[2]);
    return 0;
  }
  if (argc != 2) throw std::invalid_argument("expected an evidence directory");
  const std::filesystem::path root(argv[1]);
  verify_converter(root);
  write_show(root / "direct-reference.mkv", false, true);
  if (!avcodec_find_encoder_by_name("libx264")) {
    std::cout << "libx264 unavailable in this profile\n";
    return 0;
  }
  verify_delay();
  write_show(root / "direct.mkv", true, true);
  write_show(root / "abandoned.mkv", true, false);
  require(!std::filesystem::exists(root / "abandoned.mkv") &&
      !std::filesystem::exists(root / "abandoned.mkv.freej-part"), "abandoned show left output");
  return 0;
} catch (const std::exception &error) {
  std::cerr << error.what() << '\n';
  return 1;
}
