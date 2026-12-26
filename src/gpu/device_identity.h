#pragma once
#include "device_policy.h"
#include <SDL3/SDL.h>
#include <utility>

namespace freej_gpu {
inline std::string identity_text(const char* text) {
    std::string result;
    if(text)for(unsigned n=0;text[n]&&n<160;++n){const unsigned char c=text[n];
        result+=c>=32&&c<127&&c!='"'&&c!='\\'?char(c):'?';}
    return result.empty()?"unknown":result;
}
// Used on the actual owner device and on the smoke device, on their native thread.
// hardware_required is the property used for THIS device's creation, not a name guess.
inline Observation device_identity(SDL_GPUDevice* device,Observation observed) {
    if(!device){observed.state=ProbeState::no_device;return observed;}
    observed.driver=identity_text(SDL_GetGPUDeviceDriver(device));
    auto props=SDL_GetGPUDeviceProperties(device);
    observed.device_name=identity_text(SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_NAME_STRING,nullptr));
    observed.driver_name=identity_text(SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING,nullptr));
    observed.driver_version=identity_text(SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING,nullptr));
    observed.driver_info=identity_text(SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_DRIVER_INFO_STRING,nullptr));
    observed.adapter=Adapter::unknown;
    if(observed.driver_name=="llvmpipe"||observed.driver_name=="lavapipe"||observed.driver_name=="SwiftShader driver")
        observed.adapter=Adapter::software;
    else if(observed.hardware_required)observed.adapter=Adapter::hardware;
    observed.state=ProbeState::ready;observed.stage="device-created";
    return observed;
}
}
