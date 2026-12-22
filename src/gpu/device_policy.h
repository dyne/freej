#pragma once

#include <string>
#include <cstdint>

namespace freej_gpu {
enum class Mode { off, automatic, vulkan };
enum class ProbeState { not_run, missing_loader, no_device, failed, ready };
enum class Adapter { unknown, software, hardware };
struct Observation {
    ProbeState state = ProbeState::not_run;
    Adapter adapter = Adapter::unknown;
    std::string driver;
    bool draw_verified = false;
    bool loader_loaded = false;
    bool hardware_required = false;
    std::string device_name="unknown", driver_name="unknown", driver_version="unknown", driver_info="unknown";
    std::string stage, error;
    std::uint64_t generation=0;
    std::string video_driver;
};
struct Decision {
    int status;
    const char *reason;
    bool available;
};
Mode parse_mode(const char *value);
const char *mode_name(Mode mode);
Decision select(Mode mode, bool compiled, bool compatible, bool diagnostic,
                const Observation &observation);
std::string describe(Mode mode, bool compiled, const Observation &observation,
                     const Decision &decision);
}
