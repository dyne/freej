#include "playback.h"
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
  if (argc == 2 && (std::wstring(argv[1]) == L"-h" || std::wstring(argv[1]) == L"--help")) {
    std::cout << "FreeJ Windows local playback\nusage: freej BASE [SECOND] [OVERLAY.png]\n"
                 "       freej BASE OVERLAY.png\n"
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
  const auto utf8 = [](const wchar_t *path) {
    const auto bytes = std::filesystem::path(path).u8string();
    return std::string(reinterpret_cast<const char *>(bytes.data()), bytes.size());
  };
  const bool image_only = argc == 3 && png(argv[2]);
  return freej_windows::play(utf8(argv[1]), argc >= 3 && !image_only ? utf8(argv[2]) : "",
                             argc == 4 ? utf8(argv[3]) : image_only ? utf8(argv[2]) : "");
}
