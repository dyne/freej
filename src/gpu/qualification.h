#pragma once
#include "device_policy.h"
#include <array>
#include <limits>
#include <optional>
#include <span>
#include <string_view>

namespace freej_gpu {
enum AutoFeature : std::uint64_t {
    auto_composite=1, auto_alpha=2, auto_history=4, auto_transform=8,
    auto_cpu_effect=16, auto_multi_output=32, auto_picture=64, auto_planes=128
};
inline bool same_qualified_device(const Observation& probe,const Observation& attached) {
    return probe.draw_verified && attached.state==ProbeState::ready &&
        probe.adapter==Adapter::hardware && attached.adapter==Adapter::hardware &&
        probe.hardware_required && attached.hardware_required &&
        probe.driver==attached.driver && probe.device_name==attached.device_name &&
        probe.driver_name==attached.driver_name && probe.driver_version==attached.driver_version;
}
struct AutoWorkload {std::uint64_t features=auto_composite;unsigned width=0,height=0;};
struct AutoMeasurements {
    unsigned warmup=0,samples=0,repetitions=0;
    bool matched_inputs=false,pixels=false,recovery=false,memory_stable=false,noisy=true;
    std::uint64_t display_downloads=std::numeric_limits<std::uint64_t>::max();
    std::uint64_t reference_misses=std::numeric_limits<std::uint64_t>::max(),candidate_misses=std::numeric_limits<std::uint64_t>::max();
    std::uint64_t reference_cpu=0,candidate_cpu=0,reference_p95=0,candidate_p95=0;
    std::uint64_t control_reference_p95=0,control_candidate_p95=0;
};
struct AutoQualification {
    std::string_view backend,device,driver,version,evidence;
    std::uint64_t features=0;
    unsigned width=0,height=0;
    AutoMeasurements measured;
    bool physical_hardware=false;
    Adapter measured_adapter=Adapter::unknown;
    std::uint64_t measured_gpu_frames=0,measured_draws=0,measured_presents=0;
    std::uint64_t cpu_fallback_frames=std::numeric_limits<std::uint64_t>::max();
};
struct AutoDecision {bool eligible;const char* reason;};
// Integer thresholds, including uint64 limits; no floating-point boundary drift.
inline bool auto_reduction(std::uint64_t candidate,std::uint64_t reference,unsigned percent) {
    const auto reduction=reference/100*percent+(reference%100*percent+99)/100;
    return candidate<=reference-reduction;
}
inline AutoDecision auto_benefit(const AutoMeasurements& m) {
    if(m.warmup<60 || m.samples<600 || m.repetitions<3 || !m.matched_inputs ||
       !m.reference_cpu || !m.candidate_cpu || !m.reference_p95 || !m.candidate_p95 ||
       !m.control_reference_p95 || !m.control_candidate_p95)
        return {false,"qualification-incomplete"};
    if(m.noisy)return {false,"qualification-noisy"};
    if(!m.pixels)return {false,"qualification-pixels"};
    if(!m.recovery)return {false,"qualification-recovery"};
    if(m.display_downloads)return {false,"qualification-downloads"};
    if(!m.memory_stable)return {false,"qualification-memory"};
    if(m.candidate_misses>m.reference_misses)return {false,"qualification-deadlines"};
    const auto extra=m.control_reference_p95/100*5+m.control_reference_p95%100*5/100;
    const auto max=std::numeric_limits<std::uint64_t>::max();
    const auto control_limit=m.control_reference_p95>max-extra?max:m.control_reference_p95+extra;
    if(m.control_candidate_p95>control_limit)return {false,"qualification-control-regression"};
    if(!auto_reduction(m.candidate_cpu,m.reference_cpu,15) &&
       !auto_reduction(m.candidate_p95,m.reference_p95,10))return {false,"qualification-no-benefit"};
    return {true,"qualified-benefit"};
}
// L16 established no eligible physical Vulkan cohort.
// A row requires reviewed, retained hardware measurements.
inline std::span<const AutoQualification> shipped_qualifications() {
    static constexpr std::array<AutoQualification,0> classes{};
    return classes;
}
inline AutoDecision decide_auto(const Observation& o,std::optional<AutoWorkload> workload,
                               std::span<const AutoQualification> classes) {
    if(o.adapter==Adapter::software)return {false,"software-rejected"};
    if(o.adapter!=Adapter::hardware)return {false,"adapter-unknown"};
    if(!o.hardware_required)return {false,"hardware-unverified"};
    if(o.state!=ProbeState::ready || !o.draw_verified)return {false,"draw-unverified"};
    if(workload && (!workload->width || !workload->height))
        return {false,"qualification-incomplete"};
    if(workload && (workload->features&~std::uint64_t(255)))return {false,"qualification-features"};
    bool matching_device=false;
    for(const auto& q:classes) {
        if(o.driver!=q.backend || o.device_name!=q.device || o.driver_name!=q.driver ||
           o.driver_version!=q.version)continue;
        matching_device=true;
        if(q.evidence.empty() || !q.width || !q.height || !(q.features&auto_composite) ||
           (q.features&~std::uint64_t(255)) || q.device.empty() || q.device=="unknown" ||
           q.driver.empty() || q.driver=="unknown" || q.version.empty() || q.version=="unknown")
            return {false,"qualification-incomplete"};
        if(workload && (workload->features!=q.features ||
                        workload->width!=q.width || workload->height!=q.height))
            continue;
        const auto benefit=auto_benefit(q.measured);
        if(!benefit.eligible)return benefit;
        const auto frames=std::uint64_t(q.measured.samples)*q.measured.repetitions;
        if(!q.physical_hardware || q.measured_adapter!=Adapter::hardware)
            return {false,"qualification-hardware-evidence"};
        if(q.cpu_fallback_frames || q.measured_gpu_frames!=frames || q.measured_draws<frames || q.measured_presents<frames ||
           q.measured.reference_misses>frames || q.measured.candidate_misses>frames)
            return {false,"qualification-gpu-work"};
        return benefit;
    }
    return {false,matching_device?"qualification-features":"qualification-unknown"};
}
inline AutoDecision decide_auto(const Observation& o,AutoWorkload workload) {
    return decide_auto(o,workload,shipped_qualifications());
}
// Startup checks device readiness before any frame has supplied its workload.
inline AutoDecision decide_auto(const Observation& o) {
    return decide_auto(o,std::nullopt,shipped_qualifications());
}
}
