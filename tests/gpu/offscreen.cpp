#include "gpu/device_probe.h"
#include <fstream>
#include <iostream>
#include <string>
using namespace freej_gpu;
int main(int argc,char **argv) {
    if (argc != 3) return 2;
    const std::string selection=argv[1];
    if (selection == "sequence") {
        for (auto fault : {ProbeFault::shader,ProbeFault::target,ProbeFault::channels}) {
            const auto failed=probe_with_fault(Mode::vulkan,fault);
            if (failed.observation.state != ProbeState::failed || failed.observation.draw_verified) return 1;
            const auto recovered=probe(Mode::vulkan);
            if (!recovered.observation.draw_verified) return 1;
        }
        std::cout << "same-process-fault-recovery=3\n";
    }
    ProbeFault fault=ProbeFault::none;
    if (selection == "shader") fault=ProbeFault::shader;
    if (selection == "target") fault=ProbeFault::target;
    if (selection == "channels") fault=ProbeFault::channels;
    const auto mode=selection == "auto" ? Mode::automatic : Mode::vulkan;
    const auto result=probe_with_fault(mode,fault);
    const auto decision=select(mode,true,true,true,result.observation);
    std::cout << describe(mode,true,result.observation,decision) << '\n';
    std::cout << "mismatches=" << result.mismatches << " first=" << result.first_x << ',' << result.first_y << ',' << result.first_channel << '\n';
    std::ofstream output(argv[2],std::ios::binary);
    output.write(reinterpret_cast<const char*>(result.pixels.data()),result.pixels.size());
    if (!output) return 2;
    if (result.observation.state == ProbeState::no_device || result.observation.state == ProbeState::missing_loader) return 77;
    return result.observation.draw_verified ? 0 : 1;
}
