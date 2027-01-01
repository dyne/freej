// SPDX-License-Identifier: GPL-3.0-or-later
#include "media/h264.h"
#include "show_export.h"
#include <cerrno>
#include <vector>

namespace {
using freej_media::H264Settings;
using freej_media::detail::H264AutoMode;
using freej_media::detail::select_h264;
constexpr H264Settings settings{64, 48, {30000, 1001}, {1, 30000}, true};

void require(bool condition, const char *description) {
  if (!condition) throw std::runtime_error(description);
}

template<typename Run>
std::string rejection(Run run) {
  try { run(); }
  catch (const std::exception &error) { return error.what(); }
  throw std::runtime_error("expected encoder selection to fail");
}

struct Devices {
  const AVCodec *const stand_in = avcodec_find_encoder(AV_CODEC_ID_FFV1);
  std::vector<std::string> looked_up;
  std::string working = "h264_amf";
  std::string missing = "h264_qsv";
  std::string failed_setup;
  unsigned released = 0;
  unsigned opened = 0;
  std::uint8_t marker = 0;

  auto select(const H264Settings &input, std::string_view choice,
              H264AutoMode mode = H264AutoMode::include_vaapi) {
    return select_h264(input, choice, [&](const char *name) {
      looked_up.emplace_back(name);
      return looked_up.back() == missing ? nullptr : stand_in;
    }, [&](AVCodecContext *context, const AVCodec *) {
      ++opened;
      require(context->width == settings.width && context->height == settings.height &&
          context->pix_fmt == AV_PIX_FMT_NV12 && context->time_base.den == 30000 &&
          context->framerate.den == 1001 && (context->flags & AV_CODEC_FLAG_GLOBAL_HEADER) &&
          context->colorspace == AVCOL_SPC_BT709 && context->color_range == AVCOL_RANGE_MPEG,
          "incorrect context settings");
      context->hw_device_ctx = av_buffer_create(&marker, sizeof(marker),
          [](void *count, std::uint8_t *) { ++*static_cast<unsigned *>(count); }, &released, 0);
      if (!context->hw_device_ctx) throw std::bad_alloc();
      if (looked_up.back() == failed_setup) throw std::runtime_error("injected device preparation failure");
      return looked_up.back() == working ? 0 : AVERROR(ENODEV);
    }, mode);
  }
};
}

int main(int argc, char **argv) try {
  if (argc == 3) {
    freej_show::ShowExport options;
    options.destination = argv[1];
    options.width = settings.width;
    options.height = settings.height;
    options.fps_num = settings.fps.num;
    options.fps_den = settings.fps.den;
    options.h264 = true;
    auto error = rejection([&] { freej_show::ShowWriter writer(options); });
    require(error.find(argv[2]) != std::string::npos, error.c_str());
    return 0;
  }
  Devices devices;
  require(devices.stand_in != nullptr, "FFV1 fixture encoder missing");
  {
    auto selected = devices.select(settings, "auto");
    require(selected.context && devices.looked_up == std::vector<std::string>{
        "h264_qsv", "h264_nvenc", "h264_amf"}, "automatic fallback order changed");
    require(selected.reasons.starts_with("h264_qsv: encoder unavailable; h264_nvenc: ") &&
        devices.opened == 2 && devices.released == 1, "failed open lost reason or held resources");
  }
  require(devices.released == 2, "successful context did not release its resources");

  devices.looked_up.clear();
  auto forced = rejection([&] { devices.select(settings, "h264_nvenc"); });
  require(forced.find("h264_nvenc: ") != std::string::npos && devices.released == 3 &&
      devices.looked_up == std::vector<std::string>{"h264_nvenc"}, "forced device failure fell back");

  devices.looked_up.clear();
  devices.missing = "libx264";
  devices.working.clear();
  auto missing = rejection([&] { devices.select(settings, "auto"); });
  const std::vector<std::string> automatic_order{"h264_qsv", "h264_nvenc", "h264_amf",
#ifdef FREEJ_H264_VAAPI
      "h264_vaapi",
#endif
      "libx264"};
  require(missing.find("libx264: encoder unavailable") != std::string::npos &&
      devices.looked_up == automatic_order &&
      devices.opened == devices.released, "missing software encoder hid prior failures or leaked");

#ifdef FREEJ_H264_VAAPI
  devices.looked_up.clear();
  devices.working = "libx264";
  devices.missing.clear();
  devices.failed_setup = "h264_vaapi";
  {
    auto selected = devices.select(settings, "auto");
    require(selected.context && devices.looked_up == automatic_order &&
        selected.reasons.find("h264_vaapi: injected device preparation failure") != std::string::npos &&
        devices.released + 1 == devices.opened, "VA-API setup failure prevented software fallback or leaked");
  }
  devices.looked_up.clear();
  const auto vaapi_failure = rejection([&] { devices.select(settings, "h264_vaapi"); });
  require(vaapi_failure.find("h264_vaapi: injected device preparation failure") != std::string::npos &&
      devices.looked_up == std::vector<std::string>{"h264_vaapi"} && devices.released == devices.opened,
      "forced VA-API fell back or retained a failed device");
  devices.looked_up.clear();
  auto legacy = devices.select(settings, "auto", H264AutoMode::existing_encoders);
  require(legacy.context && devices.looked_up == std::vector<std::string>{
      "h264_qsv", "h264_nvenc", "h264_amf", "libx264"}, "implicit auto changed the encoder order");
#endif

  devices.looked_up.clear();
  auto bad_size = settings;
  bad_size.width = 63;
  require(rejection([&] { devices.select(bad_size, "auto"); }).find("even dimensions") != std::string::npos,
      "odd geometry was not rejected");
  require(rejection([&] { devices.select(settings, "invalid"); }).find("invalid FREEJ_H264_ENCODER") !=
      std::string::npos, "unknown override was not rejected");
  require(devices.looked_up.empty(), "invalid inputs performed a codec lookup");
  return 0;
} catch (const std::exception &error) {
  std::cerr << error.what() << '\n';
  return 1;
}
