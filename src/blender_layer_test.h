#pragma once
#include <blender_layer.h>
#include <functional>
#include <thread>
// Native test seam: completed GPU readback can be delayed without holding the
// shared graphics owner or any Layer/viewport lock. Product scheduling is real.
struct BlenderLayerTestAccess {
    struct BackendCosts {std::uint64_t reads=0,bytes=0;double read_ms=0,render_and_pose_ms=0;};
    static BackendCosts costs(BlenderLayer&);
    static void afterRender(BlenderLayer&,std::function<void()>);
    static void tick(BlenderLayer&);
    static void clock(BlenderLayer&,BlenderLayer::Now);
    static std::uint64_t epoch(BlenderLayer&);
    static bool changing(BlenderLayer&);
    static void beforeOpenCommit(BlenderLayer&,std::function<void()>);
    static void beforeResizeCommit(BlenderLayer&,std::function<void()>);
    static void owner(BlenderLayer&,const std::function<void(std::thread::id,std::uintptr_t)>&);
};
