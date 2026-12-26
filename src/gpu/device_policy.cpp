#include "device_policy.h"
#include "qualification.h"
#include <stdexcept>
#include <string_view>

namespace freej_gpu {
Mode parse_mode(const char *value) {
    const std::string_view text(value ? value : "");
    if (text == "off") return Mode::off;
    if (text == "auto") return Mode::automatic;
    if (text == "vulkan") return Mode::vulkan;
    if (text == "metal" || text == "direct3d12")
        throw std::invalid_argument(std::string("--gpu=") + std::string(text) +
            " unavailable: native driver is not compiled and draw-qualified (offline shader assets only)");
    throw std::invalid_argument("--gpu requires auto, off or vulkan");
}
const char *mode_name(Mode mode) {
    switch (mode) {
    case Mode::off: return "off";
    case Mode::automatic: return "auto";
    case Mode::vulkan: return "vulkan";
    }
    return "unknown";
}
Decision select(Mode mode, bool compiled, bool compatible, bool diagnostic,
                const Observation &observation) {
    const int failure = mode == Mode::vulkan ? 2 : 0;
    if (mode == Mode::off) return {0, "off", false};
    if (!compatible) return {failure, "incompatible", false};
    if (!compiled) return {failure, "compiled-out", false};
    switch (observation.state) {
    case ProbeState::not_run: return {failure, "probe-not-run", false};
    case ProbeState::missing_loader: return {failure, "missing-loader", false};
    case ProbeState::no_device: return {failure, "no-device", false};
    case ProbeState::failed: return {failure, "probe-failed", false};
    case ProbeState::ready: break;
    }
    if (observation.driver != "vulkan") return {failure, "wrong-driver", false};
    if (!observation.draw_verified) return {failure, "draw-unverified", false};
    if (mode == Mode::automatic && observation.adapter != Adapter::hardware)
        return {0, observation.adapter == Adapter::software ? "software-rejected" : "adapter-unknown", false};
    if (mode == Mode::automatic) {
        const auto qualified=decide_auto(observation);
        return {0,qualified.reason,qualified.eligible};
    }
    // Discovery and diagnostic readiness never enable the live compositor.
    if (!diagnostic) return {failure, "live-rendering-unavailable", true};
    return {0, observation.adapter == Adapter::software ? "software-validation" :
               observation.adapter == Adapter::unknown ? "adapter-unknown-validation" : "draw-verified", true};
}
std::string describe(Mode mode, bool compiled, const Observation &observation,
                     const Decision &decision) {
    const char *state = "not-run";
    switch (observation.state) {
    case ProbeState::not_run: break;
    case ProbeState::missing_loader: state = "missing-loader"; break;
    case ProbeState::no_device: state = "no-device"; break;
    case ProbeState::failed: state = "failed"; break;
    case ProbeState::ready: state = "device-created"; break;
    }
    const char *adapter = observation.adapter == Adapter::hardware ? "hardware" :
                          observation.adapter == Adapter::software ? "software" : "unknown";
    return std::string("GPU compiled=") + (compiled ? "vulkan" : "none") +
        " requested=" + mode_name(mode) + " probed=" + state +
        " driver=" + (observation.driver.empty() ? "unknown" : observation.driver) +
        " adapter=" + adapter + " draw=" + (observation.draw_verified ? "verified" : "unverified") +
        " available=" + (decision.available ? "yes" : "no") +
        " used=cpu reason=" + decision.reason +
        " loader=" + (observation.loader_loaded ? "loaded" : "unverified") +
        " hardware-required=" + (observation.hardware_required ? "yes" : "no") +
        " video=" + (observation.video_driver.empty()?"unknown":observation.video_driver) +
        " generation=" + std::to_string(observation.generation) +
        " adapter-source=" + (observation.adapter == Adapter::software ? "known-driver" :
            observation.adapter == Adapter::hardware && observation.hardware_required ? "sdl-hardware-filter" : "unknown") +
        " stage=" + (observation.stage.empty() ? "none" : observation.stage) +
        " device=\"" + observation.device_name + "\" driver-name=\"" + observation.driver_name +
        "\" driver-version=\"" + observation.driver_version + "\" driver-info=\"" +
        observation.driver_info + "\" error=\"" + observation.error + "\"";
}
}
