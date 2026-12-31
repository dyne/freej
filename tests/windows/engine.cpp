#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <plugger.h>
#include <frei0r_freej.h>
#include <jsapi.h>
#include <js/CompilationAndEvaluation.h>
#include <js/CompileOptions.h>
#include <js/GlobalObject.h>
#include <js/Initialization.h>
#include <js/Realm.h>
#include <js/SourceText.h>
extern "C" {
#include <libavutil/avutil.h>
}

#include <array>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <memory>
#include <string>

namespace {
const JSClass global_class = {
    "FreeJWindowsProbe", JSCLASS_GLOBAL_FLAGS, &JS::DefaultGlobalClassOps,
    nullptr, nullptr, nullptr
};

bool bundle(const char *id) {
    Plugger registry;
    auto effect = registry.create_filter(std::string("builtin:") + id);
    if (!effect->prepare_frame(16, 16)) return false;
    alignas(16) std::array<std::uint32_t, 256> input, first{};
    input.fill(0xff204060);
    Frei0rFrame frame{input.data(),16,16};
    double value = 0.25;
    if (!effect->set_parameter_value(1, &value)) return false;
    auto pixels = effect->process_frames_at(0, &frame, 1);
    if (!pixels) return false;
    std::memcpy(first.data(), pixels, sizeof first);
    value = 0.75;
    if (!effect->set_parameter_value(1, &value)) return false;
    pixels = effect->process_frames_at(0, &frame, 1);
    if (!pixels || !std::memcmp(first.data(), pixels, sizeof first)) {
        std::cerr << "Numeric parameter did not change the fixture pixels: " << id << '\n';
        return false;
    }
    std::cout << "Processed " << id << " at parameter 0.25 and 0.75; pixels differ\n";
    return true;
}
}

int main(int argc, char **argv) {
    if (argc != 2) {
        std::cerr << "usage: windows-engine-probe PARAMETERIZED_FILTER_ID\n";
        return 1;
    }
    std::cout << "Same-process media: SDL " << SDL_GetVersion()
              << ", FFmpeg " << av_version_info() << '\n';
    if (!JS_Init()) return 1;
    struct Shutdown { ~Shutdown() { JS_ShutDown(); } } shutdown;
    if (std::strcmp(JS_GetImplementationVersion(), "JavaScript-C161.0.1") != 0) {
        std::cerr << "SpiderMonkey runtime differs from engine.lock\n";
        return 1;
    }
    std::unique_ptr<JSContext, decltype(&JS_DestroyContext)> cx(
        JS_NewContext(32 * 1024 * 1024), JS_DestroyContext);
    if (!cx || !JS::InitSelfHostedCode(cx.get())) return 1;
    JS::RealmOptions options;
    JS::RootedObject global(cx.get(), JS_NewGlobalObject(cx.get(), &global_class,
        nullptr, JS::FireOnNewGlobalHook, options));
    if (!global) return 1;
    JSAutoRealm realm(cx.get(), global);
    if (!JS::InitRealmStandardClasses(cx.get())) return 1;
    constexpr char expression[] =
        "if (typeof Intl !== 'undefined' || typeof WebAssembly !== 'undefined') "
        "throw new Error('unexpected engine features'); 6 * 7";
    JS::SourceText<mozilla::Utf8Unit> source;
    if (!source.init(cx.get(), expression, sizeof(expression) - 1,
                     JS::SourceOwnership::Borrowed)) return 1;
    JS::CompileOptions compile(cx.get());
    compile.setFileAndLine("windows-engine-probe.js", 1);
    JS::RootedValue result(cx.get());
    if (!JS::Evaluate(cx.get(), compile, source, &result) ||
        !result.isInt32() || result.toInt32() != 42) return 1;
    if (!bundle(argv[1])) return 1;
    std::cout << "SpiderMonkey evaluated 42; packaged DLL processed a frame\n";
    return 0;
}
