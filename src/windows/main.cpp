#include <config.h>
#include <frei0r_freej.h>
#include <plugger.h>
#include "playback.h"
#include "../preview_sheet.h"
#include "show_host.h"
#include "../show_request.h"
#include "gpu_options.h"
#include "presenter.h"
#ifdef _WIN32
#include "../editor/project.h"
#include <js/Initialization.h>
#endif
#include "pacing_options.h"
#include "../engine/frame_diagnostics.h"
#include <algorithm>
#include <charconv>
#include <cmath>
#include <cwctype>
#include <filesystem>
#include <iostream>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {

constexpr char show_usage[] =
    "       freej edit render --show SHOW.js --size WIDTH HEIGHT --fps FPS\n"
    "                         --duration SECONDS -o SHOW.mkv [--preset reference|h264] [--monitor off|render|live]\n"
    "       freej edit preview --show SHOW.js --size WIDTH HEIGHT --fps FPS\n"
    "                          --frames N,N,... -o SHEET.png\n"
    "       Preview 1..16 increasing zero-based frame numbers in one labeled PNG.\n";

std::string utf8(const std::filesystem::path &path) {
  const auto bytes = path.u8string();
  return {reinterpret_cast<const char *>(bytes.data()), bytes.size()};
}

bool png(const wchar_t *path) {
  auto extension = std::filesystem::path(path).extension().wstring();
  std::transform(extension.begin(), extension.end(), extension.begin(), std::towlower);
  return extension == L".png";
}

template<typename Number>
Number number(std::wstring_view input, const char *name) {
  const std::string ascii(input.begin(), input.end());
  if (!std::all_of(input.begin(), input.end(), [](wchar_t c) { return c >= 0 && c <= 127; }))
    throw std::runtime_error(std::string("invalid ") + name);
  Number value{};
  const auto [end, error] = std::from_chars(ascii.data(), ascii.data() + ascii.size(), value);
  if (error != std::errc{} || end != ascii.data() + ascii.size())
    throw std::runtime_error(std::string("invalid ") + name);
  return value;
}

int export_show(int argc, wchar_t **argv) {
  if (argc == 2 && std::wstring_view(argv[1]) == L"--help") {
    std::cout << show_usage;
    return 0;
  }
  try {
    const bool preview = std::wstring_view(argv[0]) == L"preview";
    freej_windows::ShowExport output;
    std::string source;
    double duration = 0;
    std::optional<freej_show::Ratio> exact_duration;
    std::set<std::wstring_view> seen;
    for (int i = 1; i < argc; ++i) {
      const std::wstring_view option(argv[i]);
      const auto next = [&]() -> std::wstring_view {
        if (++i == argc) throw std::runtime_error("missing value for " + utf8(option));
        return argv[i];
      };
      if (!seen.insert(option == L"--output" ? L"-o" : option).second)
        throw std::runtime_error("unexpected show argument: " + utf8(option));
      if (option == L"--show") source = utf8(next());
      else if (option == L"--size") {
        output.width = number<int>(next(), "width");
        output.height = number<int>(next(), "height");
        if (!freej_show::valid_canvas(output.width, output.height, 4096))
          throw std::runtime_error("show dimensions must be in [1, 4096]");
      } else if (option == L"--fps") {
        const auto rate = next();
        const auto slash = rate.find(L'/');
        freej_show::Ratio value;
        if (slash == rate.npos && rate.find(L'.') != rate.npos) {
          try { value = freej_show::parse_time(utf8(rate)); }
          catch (const std::invalid_argument &) { throw std::runtime_error("invalid frame rate"); }
        } else {
          value.num = number<int>(rate.substr(0, slash), "frame rate");
          if (slash != rate.npos)
            value.den = number<int>(rate.substr(slash + 1), "frame rate denominator");
        }
        if (!freej_show::valid_cadence(value) || (slash != rate.npos && value.den > 10000))
          throw std::runtime_error("show frame rate must be in [1, 240]");
        value = freej_show::reduced(value);
        output.fps_num = static_cast<int>(value.num);
        output.fps_den = static_cast<int>(value.den);
      } else if (option == L"--preset" && !preview) {
        const auto preset = next();
        if (preset != L"reference" && preset != L"h264") throw std::runtime_error("expected reference or h264");
        output.h264 = preset == L"h264";
      } else if (option == L"--monitor" && !preview) {
        output.monitor = freej_show::monitor_mode(utf8(next()));
      } else if (option == L"--frames" && preview) {
        output.preview = freej_preview::parse_frames(utf8(next()));
      } else if (option == L"--duration" && !preview) {
        const auto time = next();
        try {
          exact_duration = freej_show::parse_time(utf8(time));
          duration = double(exact_duration->num) / exact_duration->den;
        } catch (const std::invalid_argument &) {
          // Retain the Windows CLI's floating-point duration syntax.
          const auto slash = time.find(L'/');
          duration = number<double>(time.substr(0, slash), "duration");
          if (slash != time.npos)
            duration /= number<double>(time.substr(slash + 1), "duration denominator");
        }
        if (!std::isfinite(duration) || duration <= 0 || duration > 86400)
          throw std::runtime_error("show duration must be positive and at most one day");
      } else if (option == L"-o" || option == L"--output")
        output.destination = next();
      else throw std::runtime_error("unexpected show argument: " + utf8(option));
    }
    const auto extension = output.destination.extension().wstring();
    if (preview) {
      if (source.empty() || !output.width || !output.fps_num || output.preview.empty() ||
          (extension != L".png" && extension != L".PNG"))
        throw std::runtime_error("show preview requires --show, --size, --fps, --frames and a .png output");
      output.frames = output.preview.back() + 1;
      return freej_windows::show(source, &output);
    }
    if (source.empty() || !output.width || !output.fps_num || duration <= 0 ||
        (extension != L".mkv" && extension != L".MKV"))
      throw std::runtime_error("show export requires --show, --size, --fps, --duration and a .mkv output");
    if (exact_duration) {
      const auto count = freej_show::frame_count(*exact_duration, {output.fps_num, output.fps_den});
      if (!count) throw std::runtime_error("show exceeds the supported frame count");
      output.frames = static_cast<int>(*count);
    } else {
      const double count = duration * output.fps_num / output.fps_den;
      output.frames = std::max(1, static_cast<int>(std::ceil(count - 1e-9)));
    }
    return freej_windows::show(source, &output);
  } catch (const std::exception &error) {
    std::cerr << "freej: " << error.what() << '\n' << show_usage;
    return 1;
  }
}

int list_frei0r() {
  Plugger registry;
  for (const auto &entry : registry.dll_inventory()) {
    std::cout << "dll:" << entry.id << '\t' << entry.kind << '\t' << entry.path;
    if (!entry.error.empty()) std::cout << '\t' << entry.error;
    std::cout << '\n';
  }
  return 0;
}

void help() {
  std::cout << "FreeJ Windows live playback and show rendering\n"
               "usage: freej BASE [SECOND] [OVERLAY.png]\n"
               "       freej BASE OVERLAY.png\n"
               "       freej [--record-show NEW.mkv] -j SHOW.js\n"
            << show_usage
            << "       freej --frei0r-info\n"
               "       freej --help\n\n"
               "JavaScript layers: MovieLayer, ImageLayer, GeometryLayer, VectorLayer,\n"
               "TextLayer, GeneratorLayer"
#ifdef WITH_LUNASVG
               ", SVGLayer (LunaSvgLayer)"
#endif
               ".\n"
               "Shows use add_layer, start/stop, place, set_blit, Filter, run and quit.\n"
               "Installed frei0r DLLs are in frei0r-1 beside freej.exe.\n"
               "Set FREI0R_PATH to search absolute DLL directories (separated by semicolons).\n"
               "Use --frei0r-info to list DLLs and built-in frei0r effects.\n"
               "Record the live canvas with --record-show (FFV1 video only).\n"
               "Monitor an indexed render at export speed (render) or paced (live).\n"
               "Show export defaults to lossless FFV1. Use --preset h264 for H.264.\n"
               "BASE and SECOND are local movies. Only BASE supplies live sound.\n"
               "SECOND starts at 50% opacity. PNG keeps its source alpha.\n"
               "Quote Unicode or space-containing paths in PowerShell.\n"
               "GPU options: --gpu auto|off|vulkan|direct3d12|direct3d11; --gpu-info\n"
               "Prefix: --frame-stats=NEW_FILE [--frame-stats-limit=N] (buffered JSONL).\n"
               "Shows: --pacing=deadline|legacy (live run(0) only; default deadline).\n"
               "Deadline counts JS, drawing, queue and present; legacy adds rounded full delay.\n"
               "Use --gpu=vulkan for timeline composition. Display defaults to auto.\n"
#ifdef _WIN32
               "Timeline commands: freej edit --help\n"
#endif
               "Use --gpu-info to check the display driver.\n";
}

}

static int windows_main(int argc, wchar_t **argv) {
  auto pacing = freej_windows::pacing_options(argc, argv);
  if (!pacing.diagnostic.empty()) std::cerr << pacing.diagnostic;
  if (pacing.stop) return pacing.status;
  argc = static_cast<int>(pacing.arguments.size());
  argv = pacing.arguments.data();
  auto gpu = freej_windows::gpu_options(argc, argv);
  if (!gpu.diagnostic.empty()) std::cerr << gpu.diagnostic;
  if (gpu.stop) return gpu.status;
  if (gpu.info) return freej_windows::probe_display(gpu.mode);
  freej_windows::display_driver = gpu.mode;
  argc = static_cast<int>(gpu.arguments.size());
  argv = gpu.arguments.data();
  if (argc == 2 && (std::wstring_view(argv[1]) == L"-h" || std::wstring_view(argv[1]) == L"--help")) {
    help();
    return 0;
  }
  if (argc == 2 && std::wstring_view(argv[1]) == L"--frei0r-info") return list_frei0r();
  if (argc == 5 && std::wstring_view(argv[1]) == L"--record-show" &&
      *argv[2] && std::wstring_view(argv[3]) == L"-j")
    return freej_windows::show(utf8(argv[4]), nullptr, pacing.mode, argv[2]);
  if (argc == 3 && std::wstring_view(argv[1]) == L"-j") return freej_windows::show(utf8(argv[2]), nullptr, pacing.mode);
  if (argc >= 2 && std::wstring_view(argv[1]) == L"edit") {
    if (argc >= 3 && (std::wstring_view(argv[2]) == L"render" || std::wstring_view(argv[2]) == L"preview") &&
        std::find(argv+3,argv+argc,std::wstring_view(L"--show")) != argv+argc &&
        !(argc==6 && std::wstring_view(argv[2])==L"preview" && std::wstring_view(argv[5])==L"--screen"))
      return export_show(argc - 2, argv + 2);
#ifdef _WIN32
    std::vector<std::string> paths;
    for (int i=1; i<argc; ++i) paths.push_back(utf8(argv[i]));
    std::vector<char *> args;
    for (auto &path : paths) args.push_back(path.data());
    args.push_back(nullptr);
    const bool scripts = std::find(paths.begin(), paths.end(), "--allow-scripts") != paths.end();
    if (scripts && !JS_Init()) throw std::runtime_error("cannot initialize SpiderMonkey");
    struct Shutdown {
      bool scripts;
      ~Shutdown() { if (scripts) JS_ShutDown(); }
    } shutdown{scripts};
    return freej_edit::cli(argc-1,args.data(),[](const std::string &path) { return freej_windows::show(path); },
                          freej_windows::editor_gpu_options(gpu.mode,true));
#endif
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

int wmain(int argc, wchar_t **argv) {
  return freej_engine::observation::cli(argc, argv, [&] { return windows_main(argc, argv); },
#ifdef FREEJ_GPU_REVIEW
    "unverified"
#else
    "cpu-fallback-windows-profile"
#endif
#ifdef FREEJ_PLAYBACK_TESTING
    , freej_engine::observation::testing_clock
#endif
  );
}
