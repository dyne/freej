#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace freej_windows {
// The reduced host has a CPU SDL surface presenter. Offline shader assets do
// not grant it a native GPU compositor or any additional media capabilities.
struct GpuOptions {
    std::vector<wchar_t*> arguments;
    std::string diagnostic;
    int status = 0;
    bool stop = false;
};
inline GpuOptions gpu_options(int argc, wchar_t** argv) {
    GpuOptions result;
    if (argc > 0) result.arguments.push_back(argv[0]);
    std::wstring mode = L"off";
    bool selected = false, info = false;
    const auto fail = [&](const std::string& reason) {
        result.status = 2;
        result.stop = true;
        if (!result.arguments.empty()) result.arguments.resize(1);
        result.diagnostic = "GPU startup: " + reason + "\n";
        return result;
    };
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view value(argv[i]);
        if (value == L"-j" || value == L"--show" || value == L"--record-show" || value == L"--monitor") {
            result.arguments.push_back(argv[i]);
            if (i + 1 < argc) result.arguments.push_back(argv[++i]);
        } else if (value == L"--gpu-info") {
            if (info) return fail("duplicate --gpu-info");
            info = true;
        } else if (value == L"--gpu" || value.starts_with(L"--gpu=")) {
            if (selected) return fail("duplicate --gpu");
            selected = true;
            if (value == L"--gpu") {
                if (++i == argc) return fail("--gpu requires auto, off or a driver name");
                mode = argv[i];
            } else mode = value.substr(6);
            if (mode != L"off" && mode != L"auto" && mode != L"vulkan" &&
                mode != L"direct3d12" && mode != L"metal")
                return fail("--gpu requires auto, off, vulkan, direct3d12 or metal");
        } else if (value.starts_with(L"--gpu")) {
            return fail("invalid GPU option");
        } else result.arguments.push_back(argv[i]);
    }
    if (info) {
        if (!selected) mode = L"auto";
        for (size_t i = 1; i < result.arguments.size(); ++i) {
            const std::wstring_view argument(result.arguments[i]);
            if (argument == L"-j") {
                if (++i == result.arguments.size()) return fail("-j requires a script path");
            } else if (argument.starts_with(L"-") && argument != L"-h" && argument != L"--help")
                return fail("unsupported option with --gpu-info");
        }
    }
    const std::string requested(mode.begin(), mode.end()); // validated ASCII names only
    result.diagnostic = "GPU compiled=none requested=" + requested +
        " driver=none draw=unverified available=no used=cpu reason=";
    if (mode != L"off" && mode != L"auto") {
        result.diagnostic += "compiled-out profile=windows-lite\n";
        result.status = 2;
        result.stop = true;
    } else {
        result.diagnostic += mode == L"off" ? "off" : "windows-profile-cpu-only";
        result.diagnostic += " profile=windows-lite\n";
        result.stop = info;
        if (!selected && !info) result.diagnostic.clear();
    }
    return result;
}
}
