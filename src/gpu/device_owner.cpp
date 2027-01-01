#include "device_owner.h"
#include "device_identity.h"
#include "resources.h"
#include "../sdl_video_thread.h"
#include <exception>
#include <stdexcept>
#include <thread>

namespace freej_gpu {
namespace {
// This module lives in the executable, so initialization precedes worker creation.
const std::thread::id native_thread=std::this_thread::get_id();
std::atomic<std::uint64_t> next_generation{1};
#ifdef FREEJ_GPU_TESTING
std::atomic<bool> cancel_dispatch{false};
#endif
std::string detail(const char *text) {
    std::string result;
    if (text) for (unsigned n=0;text[n] && n<160;++n) {
        const unsigned char c=text[n];
        result+=c>=32 && c<127 && c!='"' && c!='\\' ? char(c) : '?';
    }
    return result.empty() ? "unknown" : result;
}
}
bool DeviceOwner::is_native_thread() noexcept { return std::this_thread::get_id()==native_thread; }
bool DeviceOwner::dispatch(const std::function<void()>& work) {
    if (!is_native_thread() && !SDL_WasInit(SDL_INIT_EVENTS)) return false;
    bool ran=false;
    std::exception_ptr failure;
#ifdef FREEJ_GPU_TESTING
    if (cancel_dispatch.load()) return false;
#endif
    const bool dispatched=on_sdl_video_thread<false>([&] {
        // SDL may invoke a callback inline on a worker when events are absent.
        if (!is_native_thread()) return;
        ran=true;
        try { work(); } catch (...) { failure=std::current_exception(); }
    });
    if (failure) std::rethrow_exception(failure);
    return dispatched && ran; // Also rejects callbacks cancelled by SDL shutdown.
}
DeviceOwner::DeviceOwner(std::uint64_t default_byte_limit)
    :default_byte_limit_(default_byte_limit ? default_byte_limit : default_resource_budget) {
    if (!is_native_thread()) throw std::logic_error("GPU owner construction requires the native SDL thread");
}
DeviceOwner::~DeviceOwner() {
    // Ownership itself never crosses to a worker; only requests do. External
    // global SDL_Quit before this destructor violates the host lifetime contract.
    if (!is_native_thread() || active_) std::terminate();
    request_stop(generation()); close_native();
}
void DeviceOwner::close_native() noexcept {
    if (active_) return;
    resources_.reset(); // Fences/resources retire before their SDL device.
    transition_renderer_.reset(); // Device-bound pipeline never survives an epoch.
    color_renderer_.reset();
    spatial_renderer_.reset();
    fusion_renderer_.reset();
    editor_renderer_.reset();
    for(auto *window:borrowed_windows_)SDL_ReleaseWindowFromGPUDevice(device_,window);
    borrowed_windows_.clear();
    if (claimed_) { SDL_ReleaseWindowFromGPUDevice(device_,window_); claimed_=false; }
    if (window_) { if(owns_window_)SDL_DestroyWindow(window_); window_=nullptr;owns_window_=false; }
    if (device_) { SDL_DestroyGPUDevice(device_); device_=nullptr; }
    if (video_) { SDL_QuitSubSystem(SDL_INIT_VIDEO); video_=false; }
    if (loader_) { SDL_UnloadObject(loader_); loader_=nullptr; }
    if (props_) { SDL_DestroyProperties(props_); props_=0; }
    state_=failed_ ? DeviceState::failed : DeviceState::uninitialized;
}
bool DeviceOwner::request_stop(std::uint64_t generation) noexcept {
    if (!generation || generation_.load()!=generation) return false;
    // Monotonic generation stamps make a late old request harmless, including
    // the race where native retry publishes a replacement between these loads.
    auto previous=requested_stop_.load();
    while (previous<generation && !requested_stop_.compare_exchange_weak(previous,generation)) {}
    return generation_.load()==generation;
}
bool DeviceOwner::retire() {
    if (!is_native_thread()) return false;
    request_stop(generation()); close_native(); return true;
}
void DeviceOwner::fail() {
    if (!is_native_thread()) throw std::logic_error("GPU failure must be recorded on native owner");
    failed_=true; request_stop(generation());
    if (!active_) close_native();
}
void DeviceOwner::lose() {
    if (!is_native_thread()) throw std::logic_error("GPU loss requires the native SDL thread");
    if (resources_) resources_->abandon();
    fail();
}
ResourcePool &DeviceOwner::resources(std::uint64_t generation,std::uint64_t byte_limit) {
    if (!is_native_thread() || !active_ || state()!=DeviceState::ready || generation!=generation_)
        throw std::logic_error("GPU resources require a current admitted operation");
    if (!resources_) {
        resource_stats_=std::make_shared<ResourceStats>();
        resource_stats_->limit=byte_limit ? byte_limit : default_byte_limit_;
        resources_=std::make_unique<ResourcePool>(device_,generation,*resource_stats_,[this] { fail(); },[this] { return active_ && state()==DeviceState::ready; });
    } else if (byte_limit && byte_limit!=resource_stats_->limit) throw std::logic_error("live GPU budget cannot change");
    return *resources_;
}
ResourceStats DeviceOwner::resource_stats() const {
    if (!is_native_thread()) throw std::logic_error("GPU accounting requires native observation");
    return resource_stats_ ? *resource_stats_:ResourceStats{default_byte_limit_};
}
std::uint64_t DeviceOwner::editor_source_upload_bytes() const {
    if (!is_native_thread()) throw std::logic_error("GPU accounting requires native observation");
    return resources_ ? resources_->uploads().upload_bytes : 0;
}
std::uint64_t DeviceOwner::transition_pipeline_builds() const {
    if(!is_native_thread())throw std::logic_error("native transition accounting required");
    return transition_pipeline_builds_;
}
std::uint64_t DeviceOwner::color_pipeline_builds() const {
    if(!is_native_thread())throw std::logic_error("native color accounting required");
    return color_pipeline_builds_;
}
SpatialStats DeviceOwner::spatial_stats() const {
    if(!is_native_thread())throw std::logic_error("native spatial accounting required");
    return spatial_stats_;
}
FusionStats DeviceOwner::fusion_stats() const {
    if(!is_native_thread())throw std::logic_error("native fusion accounting required");
    return fusion_stats_;
}
Observation DeviceOwner::start(Mode mode) {
    Observation observation;
    if (!is_native_thread()) { observation.state=ProbeState::failed; observation.stage="owner-thread"; return observation; }
    if (active_ || device_) { observation.state=ProbeState::failed; observation.stage="owner-busy"; return observation; }
    if (mode==Mode::off) return observation;
    close_native(); failed_=false; state_=DeviceState::uninitialized; failure_stage_="none";
    const auto reject=[&](const char *stage,ProbeState state) {
        observation.state=state; observation.stage=stage; observation.error=detail(SDL_GetError());
        failed_=true; close_native(); return observation;
    };
    const char *library=SDL_GetHint(SDL_HINT_VULKAN_LIBRARY);
    if (!library || !*library) {
#if defined(SDL_PLATFORM_WINDOWS)
        library="vulkan-1.dll";
#elif defined(SDL_PLATFORM_APPLE)
        library="libvulkan.1.dylib";
#else
        library="libvulkan.so.1";
#endif
    }
    loader_=SDL_LoadObject(library);
    if (!loader_) return reject("loader",ProbeState::missing_loader);
    observation.loader_loaded=true;
    if (!SDL_LoadFunction(loader_,"vkGetInstanceProcAddr")) return reject("loader-entrypoint",ProbeState::missing_loader);
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO)) return reject("video-init",ProbeState::no_device);
    video_=true;
    if(const char *driver=SDL_GetCurrentVideoDriver())observation.video_driver=driver;
    props_=SDL_CreateProperties();
    if (!props_) return reject("create-properties",ProbeState::failed);
    observation.hardware_required=mode==Mode::automatic;
    if (!SDL_SetStringProperty(props_,SDL_PROP_GPU_DEVICE_CREATE_NAME_STRING,"vulkan") ||
        !SDL_SetBooleanProperty(props_,SDL_PROP_GPU_DEVICE_CREATE_SHADERS_SPIRV_BOOLEAN,true) ||
        !SDL_SetBooleanProperty(props_,SDL_PROP_GPU_DEVICE_CREATE_DEBUGMODE_BOOLEAN,false) ||
        !SDL_SetBooleanProperty(props_,SDL_PROP_GPU_DEVICE_CREATE_VERBOSE_BOOLEAN,false) ||
        !SDL_SetBooleanProperty(props_,SDL_PROP_GPU_DEVICE_CREATE_VULKAN_REQUIRE_HARDWARE_ACCELERATION_BOOLEAN,observation.hardware_required))
        return reject("set-properties",ProbeState::failed);
    device_=SDL_CreateGPUDeviceWithProperties(props_);
    if (!device_) return reject("device-create",ProbeState::no_device);
    observation.driver=detail(SDL_GetGPUDeviceDriver(device_));
    if(observation.driver!="vulkan")return reject("wrong-driver",ProbeState::failed);
    generation_=next_generation.fetch_add(1);
    observation.generation=generation_;
    state_=DeviceState::ready;
    if (stopping()) { close_native(); observation.state=ProbeState::failed; observation.stage="cancelled"; return observation; }
    return device_identity(device_,std::move(observation));
}
bool DeviceOwner::operate(std::uint64_t generation,const std::function<void(SDL_GPUDevice*)>& work) {
    bool admitted=false;
    const bool dispatched=dispatch([&] {
        if (state()!=DeviceState::ready || stopping() || generation!=generation_) return;
        admitted=true; ++active_;
        try { work(device_); }
        catch (...) { --active_; fail(); throw; }
        --active_;
        if (stopping()) close_native();
    });
    return dispatched && admitted;
}
bool DeviceOwner::claim_window(std::uint64_t generation,int width,int height) {
    bool claimed=false;
    const bool admitted=operate(generation,[&](SDL_GPUDevice *device) {
        if (window_) return;
        window_=SDL_CreateWindow("FreeJ GPU validation",width,height,SDL_WINDOW_HIDDEN);
        owns_window_=true;
        if (!window_) { failure_stage_="window-create"; fail(); return; }
#ifdef FREEJ_GPU_TESTING
        if (fail_claim_) SDL_SetError("injected window claim failure");
        else
#endif
        claimed_=SDL_ClaimWindowForGPUDevice(device,window_);
        if (!claimed_) { failure_stage_="window-claim"; fail(); return; }
        claimed=true;
    });
    return admitted && claimed;
}
bool DeviceOwner::claim_borrowed(std::uint64_t generation,SDL_Window *window) {
    bool result=false;
    operate(generation,[&](auto *device) {
        if(!window || borrowed_windows_.contains(window))return;
        // Reserve bookkeeping before SDL claims the borrowed lifetime.
        borrowed_windows_.insert(window);
        if(SDL_ClaimWindowForGPUDevice(device,window))result=true;
        else borrowed_windows_.erase(window);
    });
    return result;
}
bool DeviceOwner::release_borrowed(std::uint64_t generation,SDL_Window *window) {
    bool result=false;
    operate(generation,[&](auto *device) {
        if(!borrowed_windows_.erase(window))return;
        SDL_ReleaseWindowFromGPUDevice(device,window);result=true;
    });
    return result;
}
#ifdef FREEJ_GPU_TESTING
void DeviceOwner::cancel_dispatch_for_test(bool value) { cancel_dispatch=value; }
#endif
}
