#pragma once
#include "device_policy.h"
#include <array>
#include <cstdint>
#include <functional>

namespace freej_gpu {
struct ProbeResult {
    Observation observation;
    std::array<std::uint8_t, 7*5*4> pixels{};
    unsigned mismatches=0;
    int first_x=-1, first_y=-1, first_channel=-1;
};
// Isolated offscreen self-test, called before a live Context exists. No window,
// borrowed storage or retained device escapes this call. SDL video references
// are balanced; this function never calls global SDL_Quit.
ProbeResult probe(Mode mode);
#ifdef FREEJ_GPU_TESTING
class DeviceOwner;
enum class ProbeFault { none, shader, target, channels };
ProbeResult probe_with_fault(Mode mode, ProbeFault fault);
ProbeResult probe_owned_for_test(DeviceOwner &owner, Observation initial, const std::function<void()>& after_submit);
#endif
}
