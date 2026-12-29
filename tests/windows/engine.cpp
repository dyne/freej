#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#include <frei0r/bundle.h>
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
#include <set>
#include <string>

namespace {
const JSClass global_class = {
    "FreeJWindowsProbe", JSCLASS_GLOBAL_FLAGS, &JS::DefaultGlobalClassOps,
    nullptr, nullptr, nullptr
};

bool bundle(const char *id) {
    std::set<std::string> ids;
    for (std::size_t i = 0; i < f0r_bundle_plugin_count(); ++i) {
        const auto *entry = f0r_bundle_plugin_by_index(i);
        if (!entry || entry->descriptor_size < F0R_PLUGIN_DESCRIPTOR_SIZE ||
            entry->descriptor_version != F0R_PLUGIN_DESCRIPTOR_VERSION ||
            !entry->id || !*entry->id || !ids.insert(entry->id).second ||
            f0r_bundle_plugin_by_id(entry->id) != entry) {
            std::cerr << "Invalid/duplicate embedded descriptor at index " << i << '\n';
            return false;
        }
        std::cout << "embedded " << entry->id << '\n';
    }
    const auto *effect = f0r_bundle_plugin_by_id(id);
    if (ids.empty() || !effect || !effect->init || !effect->deinit ||
        !effect->get_plugin_info || !effect->get_param_info ||
        !effect->construct || !effect->destruct || !effect->set_param_value ||
        !effect->get_param_value || !effect->update || !effect->init()) {
        std::cerr << "Missing parameterized filter/lifecycle callbacks: " << id << '\n';
        return false;
    }
    struct Deinit {
        const f0r_plugin_descriptor_t *effect;
        ~Deinit() { effect->deinit(); }
    } deinit{effect};
    f0r_plugin_info_t info{};
    effect->get_plugin_info(&info);
    if (info.plugin_type != F0R_PLUGIN_TYPE_FILTER || info.num_params <= 0) {
        std::cerr << "Expected a parameterized filter: " << id << '\n';
        return false;
    }
    int parameter = -1;
    for (int i = 0; i < info.num_params; ++i) {
        f0r_param_info_t description{};
        effect->get_param_info(&description, i);
        if (description.type == F0R_PARAM_DOUBLE) { parameter = i; break; }
    }
    if (parameter < 0) {
        std::cerr << "Select a filter with a numeric parameter: " << id << '\n';
        return false;
    }
    const auto instance = effect->construct(16, 16);
    if (!instance) return false;
    struct Destruct {
        const f0r_plugin_descriptor_t *effect;
        f0r_instance_t instance;
        ~Destruct() { effect->destruct(instance); }
    } destruct{effect, instance};
    alignas(16) std::array<std::uint32_t, 256> input, first{}, second{};
    input.fill(0xff204060);
    double value = 0.25;
    effect->set_param_value(instance, &value, parameter);
    effect->update(instance, 0.0, input.data(), first.data());
    value = 0.75;
    effect->set_param_value(instance, &value, parameter);
    effect->update(instance, 0.0, input.data(), second.data());
    if (first == second) {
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
    std::cout << "SpiderMonkey evaluated 42; embedded bundle processed a frame\n";
    return 0;
}
