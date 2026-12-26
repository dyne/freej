#include "gpu/device_policy.h"
#include <iostream>
#include <stdexcept>
#include <string>
using namespace freej_gpu;
int main() {
    int controls=0;
    auto check=[&](Mode mode, bool compiled, bool compatible, bool info,
                   Observation observation, int status, const char *reason, bool available) {
        const auto result=select(mode,compiled,compatible,info,observation);
        if (result.status != status || std::string(result.reason) != reason || result.available != available)
            throw std::runtime_error(std::string("policy mismatch: ")+reason);
        const auto diagnostic=describe(mode,compiled,observation,result);
        if (diagnostic.find("used=cpu") == std::string::npos ||
            diagnostic.find(std::string("reason=")+reason) == std::string::npos)
            throw std::runtime_error("false GPU usage or missing reason");
        ++controls;
    };
    Observation ready{ProbeState::ready,Adapter::hardware,"vulkan",true};ready.hardware_required=true;
    check(Mode::off,true,true,true,{},0,"off",false);
    check(Mode::automatic,false,true,true,{},0,"compiled-out",false);
    check(Mode::vulkan,false,true,true,{},2,"compiled-out",false);
    check(Mode::automatic,true,false,true,ready,0,"incompatible",false);
    check(Mode::vulkan,true,false,true,ready,2,"incompatible",false);
    check(Mode::automatic,true,true,true,{},0,"probe-not-run",false);
    for (auto mode : {Mode::automatic,Mode::vulkan}) {
        const int status=mode == Mode::vulkan ? 2 : 0;
        check(mode,true,true,true,{ProbeState::missing_loader},status,"missing-loader",false);
        check(mode,true,true,true,{ProbeState::no_device},status,"no-device",false);
        check(mode,true,true,true,{ProbeState::failed},status,"probe-failed",false);
        check(mode,true,true,true,{ProbeState::ready,Adapter::hardware,"metal",true},status,"wrong-driver",false);
        check(mode,true,true,true,{ProbeState::ready,Adapter::hardware,"vulkan",false},status,"draw-unverified",false);
        check(mode,true,true,true,ready,0,mode==Mode::automatic?"qualification-unknown":"draw-verified",mode!=Mode::automatic);
        check(mode,true,true,false,ready,status,mode==Mode::automatic?"qualification-unknown":"live-rendering-unavailable",mode!=Mode::automatic);
    }
    check(Mode::automatic,true,true,true,{ProbeState::ready,Adapter::software,"vulkan",true},0,"software-rejected",false);
    check(Mode::automatic,true,true,true,{ProbeState::ready,Adapter::unknown,"vulkan",true},0,"adapter-unknown",false);
    check(Mode::vulkan,true,true,true,{ProbeState::ready,Adapter::software,"vulkan",true},0,"software-validation",true);
    check(Mode::vulkan,true,true,true,{ProbeState::ready,Adapter::unknown,"vulkan",true},0,"adapter-unknown-validation",true);
    for (const char *bad : {"", "AUTO", "metal", "vulkan,off"}) {
        bool rejected=false;
        try { (void)parse_mode(bad); } catch (const std::invalid_argument &) { rejected=true; }
        if (!rejected) throw std::runtime_error("invalid mode accepted");
        ++controls;
    }
    if (parse_mode("auto") != Mode::automatic || parse_mode("off") != Mode::off ||
        parse_mode("vulkan") != Mode::vulkan) throw std::runtime_error("valid mode rejected");
    std::cout << controls+1 << " policy controls passed\n";
}
