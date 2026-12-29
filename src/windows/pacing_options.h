#pragma once
#include "../engine/live_pacing.h"
#include <string>
#include <string_view>
#include <vector>

namespace freej_windows {
using freej_engine::LivePacing;
struct PacingOptions {
  std::vector<wchar_t *> arguments;
  LivePacing mode = LivePacing::deadline;
  std::string diagnostic;
  int status = 0;
  bool selected = false, stop = false;
};
/// Remove validated live-pacing selectors while preserving other wide argv.
inline PacingOptions pacing_options(int argc, wchar_t **argv) {
  PacingOptions result;
  if (argc > 0) result.arguments.push_back(argv[0]);
  const auto fail = [&](const char *why) {
    result.status = 2; result.stop = true;
    result.diagnostic = std::string("Live pacing startup: ") + why + "\n";
    return result;
  };
  for (int i = 1; i < argc; ++i) {
    const std::wstring_view value(argv[i]);
    // Paths and values can themselves spell a selector. Preserve them exactly,
    // including the show/export/GPU arguments subsequently parsed by main.
    int values = value == L"--size" ? 2 :
      (value == L"-j" || value == L"--show" || value == L"-o" || value == L"--output" ||
       value == L"--fps" || value == L"--frames" || value == L"--record-show" || value == L"--monitor" || value == L"--duration" || value == L"--gpu") ? 1 : 0;
    if (values) {
      result.arguments.push_back(argv[i]);
      while (values-- && i + 1 < argc) result.arguments.push_back(argv[++i]);
    } else if (value == L"--pacing" || value.starts_with(L"--pacing=")) {
      if (result.selected) return fail("duplicate --pacing");
      result.selected = true;
      std::wstring_view mode;
      if (value == L"--pacing") {
        if (++i == argc) return fail("--pacing requires deadline or legacy");
        mode = argv[i];
      } else mode = value.substr(9);
      if (mode == L"deadline") result.mode = LivePacing::deadline;
      else if (mode == L"legacy") result.mode = LivePacing::legacy;
      else return fail("--pacing requires deadline or legacy");
    } else if (value.starts_with(L"--pacing")) return fail("invalid pacing option");
    else result.arguments.push_back(argv[i]);
  }
  return result;
}
}
