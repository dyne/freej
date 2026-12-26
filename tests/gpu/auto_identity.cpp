#include "gpu/device_identity.h"
#include "gpu/device_owner.h"
#include "gpu/qualification.h"
#include "replay_fixture.h"
#include <fstream>
#include <iostream>
using namespace freej_gpu;
using freej_gpu_test::require;
int main(int argc,char** argv)try {
    require(argc==3,"identity destination mode");DeviceOwner owner;auto observed=owner.start(Mode::vulkan);
    if(owner.state()!=DeviceState::ready)return 77;
    if(std::string(argv[2])=="unpopulated")observed=Observation{};
    require(observed.state==ProbeState::ready && observed.driver=="vulkan" && observed.device_name!="unknown",
            "attached identity missing");
    owner.operate(owner.generation(),[&](auto* device){
        auto actual=device_identity(device,observed);
        require(actual.device_name==observed.device_name && actual.driver_name==observed.driver_name &&
            actual.driver_version==observed.driver_version && actual.adapter==observed.adapter,"actual owner properties");
        require(!observed.hardware_required && !observed.draw_verified,"creation proof preserved");
        Observation hardware=observed;hardware.adapter=Adapter::hardware;hardware.hardware_required=true;hardware.draw_verified=true;
        require(!same_qualified_device(hardware,observed),"forced attachment cannot inherit hardware qualification");
        if(observed.driver_name=="llvmpipe"||observed.driver_name=="lavapipe"||observed.driver_name=="SwiftShader driver")
            require(observed.adapter==Adapter::software,"actual software classifier");
        using freej_gpu_test::Json;
        std::ofstream out(argv[1]);out<<Json(Json::Object{{"driver",observed.driver},{"device",observed.device_name},
            {"driver_name",observed.driver_name},{"version",observed.driver_version},
            {"adapter",observed.adapter==Adapter::software?"software":"unknown"},{"hardware_required",observed.hardware_required},
            {"state_ready",true},{"draw_verified",observed.draw_verified}}).dump()<<'\n';require(bool(out),"identity receipt");
    });
    require(owner.retire(),"retired owner");std::cout<<"actual owner identity verified\n";return 0;
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}
