#pragma once
#include "device_policy.h"
#include "engine/frame_storage.h"
#include <SDL3/SDL.h>
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <vector>

namespace freej_edit {struct SequencePreview;}
namespace freej_gpu {
enum class DeviceState { uninitialized, ready, retiring, failed };
class ResourcePool;
struct ResourceStats;
struct FrameAdmission;
struct FrameToken;
struct GraphTextureInput;
struct ColorPlan;
struct SpatialPlan;
struct TransitionPlan;
struct TransitionInput;
class TransitionRenderer;
struct ColorInput;
class ColorRenderer;
struct SpatialInput;
class SpatialRenderer;
struct SpatialStats { std::uint64_t pipeline_builds=0,draws=0,generations=0; };
struct FusionStats { std::uint64_t pipeline_builds=0,draws=0; };
class FusionRenderer;
class EditorRenderer;

// Private executable-side owner. Construct/destroy on the native SDL thread.
// All resource work stays on that thread; request_stop never waits or calls SDL.
// Callers must release engine/JS/list/surface locks before synchronous dispatch.
class DeviceOwner final {
public:
    explicit DeviceOwner(std::uint64_t default_byte_limit=0);
    ~DeviceOwner();
    DeviceOwner(const DeviceOwner&)=delete;
    DeviceOwner& operator=(const DeviceOwner&)=delete;
    DeviceOwner(DeviceOwner&&)=delete;
    DeviceOwner& operator=(DeviceOwner&&)=delete;

    Observation start(Mode mode); // Explicit retry boundary, on native owner.
    bool operate(std::uint64_t generation, const std::function<void(SDL_GPUDevice*)>& work);
    bool claim_window(std::uint64_t generation,int width,int height);
    bool claim_borrowed(std::uint64_t generation,SDL_Window*);
    bool release_borrowed(std::uint64_t generation,SDL_Window*);
    bool request_stop(std::uint64_t generation) noexcept;
    bool retire(); // Native-only; workers publish a generation-bound stop.
    void fail(); // Called by an active native operation; cleanup is deferred.
    void lose(); // Stop admission and abandon completion queries after device loss.
    ResourcePool &resources(std::uint64_t generation,std::uint64_t byte_limit=0);
    ResourceStats resource_stats() const;
    std::uint64_t transition_pipeline_builds() const;
    std::uint64_t color_pipeline_builds() const;
    SpatialStats spatial_stats() const;
    FusionStats fusion_stats() const;
    std::uint64_t editor_pipeline_builds() const {return editor_pipeline_builds_;}
    std::uint64_t editor_draws() const {return editor_draws_;}
    std::uint64_t editor_color_draws() const {return editor_color_draws_;}
    std::uint64_t editor_spatial_draws() const {return editor_spatial_draws_;}
    std::uint64_t editor_source_upload_bytes() const;
    DeviceState state() const noexcept {
        const auto value=state_.load();
        return value==DeviceState::ready && stopping() ? DeviceState::retiring : value;
    }
    std::uint64_t generation() const noexcept { return generation_.load(); }
    bool stopping() const noexcept {
        const auto current=generation_.load();
        return current && requested_stop_.load()>=current;
    }
    const char *failure_stage() const noexcept { return failure_stage_; } // Native-only.
    static bool is_native_thread() noexcept;
    static bool dispatch(const std::function<void()>& work);
#ifdef FREEJ_GPU_TESTING
    void fail_window_claim_for_test() { fail_claim_=true; }
    static void cancel_dispatch_for_test(bool value);
#endif
private:
    friend FrameAdmission render_editor_preview(DeviceOwner&,std::uint64_t,const freej_edit::SequencePreview&,bool,std::shared_ptr<const void>,unsigned,bool);
    friend bool encode_picture_color(DeviceOwner&,FrameToken,const ColorPlan&,const std::vector<GraphTextureInput>&);
    friend bool encode_picture_color_run(DeviceOwner&,FrameToken,const std::vector<ColorPlan>&,const std::vector<GraphTextureInput>&);
    friend bool encode_picture_spatial(DeviceOwner&,FrameToken,const SpatialPlan&,const std::vector<GraphTextureInput>&);
    friend bool encode_picture_transition(DeviceOwner&,FrameToken,const TransitionPlan&,const std::vector<GraphTextureInput>&);
    friend FrameAdmission render_transition(DeviceOwner&,std::uint64_t,const TransitionInput&,bool);
    friend FrameAdmission render_color(DeviceOwner&,std::uint64_t,const ColorInput&,bool);
    friend FrameAdmission render_spatial(DeviceOwner&,std::uint64_t,const SpatialInput&,bool);
    friend FrameAdmission render_color_run(DeviceOwner&,std::uint64_t,const freej_engine::FrameLease&,const std::vector<ColorInput>&,bool,bool);
    void close_native() noexcept;
    std::atomic<DeviceState> state_{DeviceState::uninitialized};
    std::atomic<std::uint64_t> generation_{0};
    std::atomic<std::uint64_t> requested_stop_{0};
    // The following fields are accessed only on the captured native thread.
    SDL_PropertiesID props_=0;
    SDL_SharedObject *loader_=nullptr;
    SDL_GPUDevice *device_=nullptr;
    std::uint64_t default_byte_limit_;
    std::shared_ptr<ResourceStats> resource_stats_;
    std::unique_ptr<ResourcePool> resources_;
    std::shared_ptr<TransitionRenderer> transition_renderer_;
    std::uint64_t transition_pipeline_builds_=0;
    std::shared_ptr<ColorRenderer> color_renderer_;
    std::uint64_t color_pipeline_builds_=0;
    std::shared_ptr<SpatialRenderer> spatial_renderer_;
    SpatialStats spatial_stats_;
    std::shared_ptr<FusionRenderer> fusion_renderer_;
    FusionStats fusion_stats_;
    std::shared_ptr<EditorRenderer> editor_renderer_;
    std::uint64_t editor_pipeline_builds_=0;
    std::uint64_t editor_draws_=0;
    std::uint64_t editor_color_draws_=0,editor_spatial_draws_=0;
    SDL_Window *window_=nullptr;
    std::set<SDL_Window*> borrowed_windows_;
    bool owns_window_=false;
    bool video_=false, claimed_=false, failed_=false;
    unsigned active_=0;
    const char *failure_stage_="none";
#ifdef FREEJ_GPU_TESTING
    bool fail_claim_=false;
#endif
};
}
