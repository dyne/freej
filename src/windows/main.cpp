#include "playback.h"
#include "show_host.h"
#include "gpu_options.h"
#include <filesystem>
#include <iostream>
#include <string>
#include <algorithm>
#include <cwctype>

namespace {
bool png(const wchar_t *path) {
  auto extension = std::filesystem::path(path).extension().wstring();
  std::transform(extension.begin(), extension.end(), extension.begin(), std::towlower);
  return extension == L".png";
}
}

int wmain(int argc, wchar_t **argv) {
  auto gpu = freej_windows::gpu_options(argc, argv);
  if (!gpu.diagnostic.empty()) std::cerr << gpu.diagnostic;
  if (gpu.stop) return gpu.status;
  argc = static_cast<int>(gpu.arguments.size());
  argv = gpu.arguments.data();
  const auto utf8 = [](const wchar_t *path) {
    const auto bytes = std::filesystem::path(path).u8string();
    return std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size());
  };
  if (argc==3 && std::wstring(argv[1])==L"-j") return freej_windows::show(utf8(argv[2]));
  if (argc == 2 && (std::wstring(argv[1]) == L"-h" || std::wstring(argv[1]) == L"--help")) {
    std::cout << "FreeJ Windows local playback\nusage: freej BASE [SECOND] [OVERLAY.png]\n"
                 "       freej BASE OVERLAY.png\n"
                 "       freej -j SHOW.js\n"
                 "       --gpu auto|off|vulkan|direct3d12|metal; --gpu-info\n"
                 "GPU compiled drivers: none (windows-lite CPU presenter). Default off.\n"
                 "Auto retains CPU playback; explicit GPU drivers fail before playback.\n"
                 "Shows support MovieLayer/ImageLayer(filename), add_layer, start/stop,\n"
                 "place({x,y,width,height,opacity}), set_blit, Filter(registration),\n"
                 "add_filter, set_parameter(name or one-based index, values), run(seconds), quit.\n"
                 "The first attached movie supplies sound. Device, text, geometry, SVG,\n"
                 "PDF, Blender, encoder and controller backends are unavailable.\n"
                 "BASE and SECOND are local movies. Only BASE supplies sound.\n"
                 "SECOND starts at 50% opacity; PNG starts fully visible with source alpha.\n"
                 "Layers fit BASE without stretching. Resizing letterboxes the composition.\n"
                 "Unicode paths are supported; quote paths containing spaces.\n"
                 "Close the window to stop. -h, --help display this help.\n";
    return 0;
  }
  if (argc < 2 || argc > 4) {
    std::cerr << "freej: expected BASE [SECOND] [OVERLAY.png]; use -h for help\n";
    return 1;
  }
  for (int i = 1; i < argc; ++i) {
    if (argv[i][0] == L'-') {
      std::cerr << "freej: unsupported option; use -h for supported positional arguments\n";
      return 1;
    }
  }
  if (png(argv[1]) || (argc == 4 && (png(argv[2]) || !png(argv[3])))) {
    std::cerr << "freej: expected a BASE movie, optional SECOND movie, then optional OVERLAY.png\n";
    return 1;
  }
  const bool image_only = argc == 3 && png(argv[2]);
  return freej_windows::play(utf8(argv[1]), argc >= 3 && !image_only ? utf8(argv[2]) : "",
                             argc == 4 ? utf8(argv[3]) : image_only ? utf8(argv[2]) : "");
}
