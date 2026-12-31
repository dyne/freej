#include "windows/gpu_options.h"
#include <iostream>
#include <stdexcept>
#include <string>
#include <vector>

int main() {
    unsigned controls = 0;
    auto check = [&](std::vector<std::wstring> values, int status, bool info,
                     std::vector<std::wstring> retained, const char* diagnostic) {
        values.insert(values.begin(), L"freej.exe");
        std::vector<wchar_t*> argv;
        for (auto& value : values) argv.push_back(value.data());
        auto result = freej_windows::gpu_options(static_cast<int>(argv.size()), argv.data());
        if (result.status != status || result.stop != (status != 0) ||
            (status ? !result.diagnostic.starts_with(diagnostic) :
             (!result.diagnostic.empty() || result.mode != diagnostic || result.info != info)))
            throw std::runtime_error("Windows GPU policy mismatch");
        std::vector<std::wstring> actual;
        for (size_t i = 1; i < result.arguments.size(); ++i) actual.emplace_back(result.arguments[i]);
        if (actual != retained) throw std::runtime_error("Windows arguments changed");
        ++controls;
    };
    check({L"base é 日本.mkv"}, 0, false, {L"base é 日本.mkv"}, "auto");
    check({L"--gpu=off", L"base.mkv"}, 0, false, {L"base.mkv"}, "off");
    check({L"-j", L"show.js", L"--gpu", L"auto"}, 0, false, {L"-j", L"show.js"}, "auto");
    check({L"--gpu-info"}, 0, true, {}, "auto");
    check({L"-j", L"--gpu-info"}, 0, false, {L"-j", L"--gpu-info"}, "auto");
    check({L"-j", L"--gpu=off"}, 0, false, {L"-j", L"--gpu=off"}, "auto");
    check({L"--gpu-info", L"--gpu=auto"}, 0, true, {}, "auto");
    for (const std::wstring driver : {L"vulkan", L"direct3d12", L"direct3d11"}) {
        const std::string name(driver.begin(),driver.end());
        check({L"--gpu="+driver, L"missing.mkv"}, 0, false, {L"missing.mkv"}, name.c_str());
        check({L"--gpu-info", L"--gpu", driver}, 0, true, {}, name.c_str());
    }
    for (const auto& args : std::vector<std::vector<std::wstring>>{
            {L"--gpu"}, {L"--gpu="}, {L"--gpu=metal"}, {L"--gpu=bogus"}, {L"--gpu=off", L"--gpu=auto"},
            {L"--gpu-info", L"--gpu-info"}, {L"--gpu-info=yes"}, {L"--gpu-extra"},
            {L"--gpu-info", L"--unknown"}, {L"--gpu-info", L"-j"}})
        check(args, 2, true, {}, "GPU startup:");
    std::cout << "gpu-platforms-windows: " << controls << " real parser controls passed\n";
}
