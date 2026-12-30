#include "gpu/qualification.h"
#include "gpu/auto_workload.h"
#include <iostream>
#include <stdexcept>
using namespace freej_gpu;
int main() {
    unsigned checks=0;
    auto expect=[&](AutoDecision d,bool eligible,const char* reason){
        if(d.eligible!=eligible || std::string_view(d.reason)!=reason)throw std::runtime_error(reason);
        ++checks;
    };
    Observation hardware{ProbeState::ready,Adapter::hardware,"vulkan",true};
    hardware.hardware_required=true;hardware.device_name="synthetic-test-device";
    hardware.driver_name="synthetic-test-driver";hardware.driver_version="1";
    AutoMeasurements measured{60,600,3,true,true,true,true,false,0,0,0,10000,8500,10000,10000,10000,10500};
    AutoQualification q{"vulkan",hardware.device_name,hardware.driver_name,hardware.driver_version,
                        "test-only evidence",auto_composite|auto_alpha,1920,1080,measured};
    q.physical_hardware=true;q.measured_adapter=Adapter::hardware;
    q.measured_gpu_frames=1800;q.measured_draws=7200;q.measured_presents=1800;q.cpu_fallback_frames=0;
    auto check=[&](const AutoQualification& record,const Observation& observation,AutoWorkload w,bool ok,const char* why){
        expect(decide_auto(observation,w,std::span(&record,1)),ok,why);
    };
    const AutoWorkload preview{auto_composite|auto_alpha,1920,1080};
    check(q,hardware,preview,true,"qualified-benefit");
    check(q,hardware,{preview.features,1919,1080},false,"qualification-features");
    check(q,hardware,{preview.features,1920,1079},false,"qualification-features");
    check(q,hardware,{preview.features,0,1080},false,"qualification-incomplete");
    check(q,hardware,{auto_composite,1920,1080},false,"qualification-features");
    check(q,hardware,{preview.features|auto_multi_output,1920,1080},false,"qualification-features");
    auto other_extent=q;
    other_extent.width=1280;
    other_extent.height=720;
    const std::array classes{other_extent,q};
    expect(decide_auto(hardware,preview,classes),true,"qualified-benefit");
    auto bad=q;bad.measured.candidate_cpu=8501;check(bad,hardware,preview,false,"qualification-no-benefit");
    bad.measured.candidate_p95=9000;check(bad,hardware,preview,true,"qualified-benefit");
    bad.measured.candidate_p95=9001;check(bad,hardware,preview,false,"qualification-no-benefit");
    bad=q;bad.measured.control_candidate_p95=10501;check(bad,hardware,preview,false,"qualification-control-regression");
    bad=q;bad.physical_hardware=false;check(bad,hardware,preview,false,"qualification-hardware-evidence");
    bad=q;bad.measured_adapter=Adapter::software;check(bad,hardware,preview,false,"qualification-hardware-evidence");
    for(int missing=0;missing<4;++missing){bad=q;
        if(missing==0)bad.measured_gpu_frames=0;if(missing==1)bad.measured_draws=4;
        if(missing==2)bad.measured_presents=1799;if(missing==3)bad.cpu_fallback_frames=1;
        check(bad,hardware,preview,false,"qualification-gpu-work");}
    for(unsigned bit=0;bit<8;++bit) {
        const auto feature=std::uint64_t(1)<<bit;
        check(q,hardware,{feature,1920,1080},false,"qualification-features");
    }
    bad=q;bad.features=~std::uint64_t(0);check(bad,hardware,{std::uint64_t(1)<<63,1920,1080},false,"qualification-features");
    check(q,hardware,{preview.features,1921,1080},false,"qualification-features");
    check(q,hardware,{preview.features,1920,1081},false,"qualification-features");
    bad=q;bad.width=0;check(bad,hardware,preview,false,"qualification-incomplete");
    bad=q;bad.measured_gpu_frames=1860;check(bad,hardware,preview,false,"qualification-gpu-work");
    auto observation=hardware;observation.adapter=Adapter::software;check(q,observation,preview,false,"software-rejected");
    observation=hardware;observation.adapter=Adapter::unknown;check(q,observation,preview,false,"adapter-unknown");
    observation=hardware;observation.hardware_required=false;check(q,observation,preview,false,"hardware-unverified");
    observation=hardware;observation.draw_verified=false;check(q,observation,preview,false,"draw-unverified");
    for(int field=0;field<4;++field){observation=hardware;
        if(field==0)observation.driver="metal";if(field==1)observation.device_name="other";
        if(field==2)observation.driver_name="other";if(field==3)observation.driver_version="2";
        check(q,observation,preview,false,"qualification-unknown");
    }
    for(int gate=0;gate<11;++gate){bad=q;const char* reason="qualification-incomplete";
        if(gate==0)bad.measured.warmup=59;
        if(gate==1)bad.measured.samples=599;
        if(gate==2)bad.measured.repetitions=2;
        if(gate==3)bad.measured.matched_inputs=false;
        if(gate==4)bad.evidence="";
        if(gate==5){bad.measured.noisy=true;reason="qualification-noisy";}
        if(gate==6){bad.measured.pixels=false;reason="qualification-pixels";}
        if(gate==7){bad.measured.recovery=false;reason="qualification-recovery";}
        if(gate==8){bad.measured.display_downloads=1;reason="qualification-downloads";}
        if(gate==9){bad.measured.memory_stable=false;reason="qualification-memory";}
        if(gate==10){bad.measured.candidate_misses=1;reason="qualification-deadlines";}
        check(bad,hardware,preview,false,reason);
    }
    bad=q;bad.measured.reference_misses=bad.measured.candidate_misses=2;check(bad,hardware,preview,true,"qualified-benefit");
    bad=q;bad.measured.reference_cpu=0;check(bad,hardware,preview,false,"qualification-incomplete");
    bad=q;bad.measured.candidate_cpu=0;check(bad,hardware,preview,false,"qualification-incomplete");
    bad=q;bad.measured.candidate_p95=0;check(bad,hardware,preview,false,"qualification-incomplete");
    bad=q;bad.measured.control_candidate_p95=0;check(bad,hardware,preview,false,"qualification-incomplete");
    bad=q;bad.measured.control_reference_p95=std::numeric_limits<std::uint64_t>::max();
    bad.measured.control_candidate_p95=bad.measured.control_reference_p95;check(bad,hardware,preview,true,"qualified-benefit");
    if(!shipped_qualifications().empty())throw std::runtime_error("unexpected production qualification");
    expect(decide_auto(hardware),false,"qualification-unknown");
    if(select(Mode::automatic,true,true,false,hardware).available)throw std::runtime_error("synthetic class leaked to production");++checks;
    for(auto state:{ProbeState::not_run,ProbeState::missing_loader,ProbeState::no_device,ProbeState::failed}){
        observation=hardware;observation.state=state;
        if(select(Mode::automatic,true,true,false,observation).available)throw std::runtime_error("missing device admitted");++checks;
    }
    if(select(Mode::off,true,true,false,hardware).available || select(Mode::automatic,false,true,false,hardware).available)
        throw std::runtime_error("disabled admitted");++checks;
    if(!same_qualified_device(hardware,hardware))throw std::runtime_error("same device rejected");++checks;
    observation=hardware;observation.adapter=Adapter::software;
    if(same_qualified_device(hardware,observation))throw std::runtime_error("software attachment admitted");++checks;
    observation=hardware;observation.device_name="other";
    if(same_qualified_device(hardware,observation))throw std::runtime_error("changed attachment admitted");++checks;
    observation=hardware;observation.hardware_required=false;
    if(same_qualified_device(hardware,observation))throw std::runtime_error("unverified attachment admitted");++checks;
    CanvasInput input;input.width=640;input.height=480;input.clear=true;
    auto derived=[&](std::uint64_t features,std::size_t outputs=1,bool picture=false){
        const auto w=auto_workload(input,outputs,picture);
        if(w.features!=features || w.width!=640 || w.height!=480)throw std::runtime_error("derived workload");++checks;
    };
    derived(auto_composite);derived(auto_composite|auto_picture|auto_multi_output,2,true);
    input.clear=false;derived(auto_composite|auto_history);input.clear=true;
    FrozenDraw draw;draw.geometry.init(16,8,32);draw.blit_name="SDL";input.draws.push_back(draw);
    derived(auto_composite);auto& frozen=input.draws.back();
    frozen.placement={true,0,0,16,8,int(LayoutFit::stretch),127};derived(auto_composite|auto_alpha);
    frozen.placement.opacity=255;frozen.placement.width=32;derived(auto_composite|auto_transform);
    frozen.placement.enabled=false;frozen.filtered=true;derived(auto_composite|auto_cpu_effect);
    frozen.filtered=false;frozen.blit_name="SRCALPHA";derived(auto_composite|auto_alpha);
    frozen.blit_name="SDL";frozen.rotating=true;derived(auto_composite|auto_transform);frozen.rotating=false;
    auto frame=std::make_shared<freej_engine::Frame>();frame->planes=std::make_shared<freej_media::Nv12>();
    frozen.frame=frame;derived(auto_composite|auto_planes);frozen.frame={};
    frozen.cpu_reason="custom-blit";derived(auto_composite|(std::uint64_t(1)<<63));
    frozen.hidden=true;derived(auto_composite);
    input.width=preview.width;input.height=preview.height;
    frozen.hidden=false;frozen.cpu_reason.clear();frozen.blit_name="ALPHA";
    check(q,hardware,auto_workload(input,1),true,"qualified-benefit");
    check(q,hardware,auto_workload(input,2),false,"qualification-features");
    frozen.blit_name="SDL";
    check(q,hardware,auto_workload(input,1),false,"qualification-features");
    std::cout<<checks<<" automatic qualification controls passed\n";
}
