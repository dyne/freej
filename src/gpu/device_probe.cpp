#include "device_probe.h"
#include "device_owner.h"
#include "shader_registry.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cstring>
#include <utility>

namespace freej_gpu {
namespace {
std::string bounded(const char *text) {
    if (!text || !*text) return "unknown";
    std::string result;
    for (unsigned i=0; text[i] && i<160; ++i) {
        const unsigned char c=text[i];
        result += c >= 32 && c < 127 && c != '"' && c != '\\' ? char(c) : '?';
    }
    return result;
}
// Each field is released in reverse ownership order, including partial setup.
struct Resources {
    // Borrowed only for the enclosing DeviceOwner::operate callback.
    SDL_GPUDevice *device=nullptr;
    SDL_GPUShader *vertex=nullptr, *fragment=nullptr;
    SDL_GPUGraphicsPipeline *pipeline=nullptr;
    SDL_GPUTexture *target=nullptr;
    SDL_GPUBuffer *vertices=nullptr;
    SDL_GPUTransferBuffer *upload=nullptr, *download=nullptr;
    SDL_GPUCommandBuffer *command=nullptr;
    SDL_GPUFence *fence=nullptr;
    ~Resources() {
        if (command) SDL_CancelGPUCommandBuffer(command);
        if (fence) SDL_ReleaseGPUFence(device,fence);
        if (download) SDL_ReleaseGPUTransferBuffer(device,download);
        if (upload) SDL_ReleaseGPUTransferBuffer(device,upload);
        if (vertices) SDL_ReleaseGPUBuffer(device,vertices);
        if (target) SDL_ReleaseGPUTexture(device,target);
        if (pipeline) SDL_ReleaseGPUGraphicsPipeline(device,pipeline);
        if (fragment) SDL_ReleaseGPUShader(device,fragment);
        if (vertex) SDL_ReleaseGPUShader(device,vertex);
    }
};
std::array<std::uint8_t,4> expected(int x,int y) {
    return {std::uint8_t(17+23*x+3*y),std::uint8_t(31+7*x+29*y),
            std::uint8_t(211-19*x-11*y),std::uint8_t(255-13*x-17*y)};
}
ProbeResult draw(DeviceOwner &owner,Resources &resources,ProbeResult result,int fault,
                 const std::function<void()>& after_submit) {
    auto &observation=result.observation;
    const auto fail=[&](const char *stage, ProbeState state=ProbeState::failed) {
        observation.state=state; observation.stage=stage;
        observation.error=bounded(SDL_GetError());
        owner.fail();
        return result;
    };
    observation.driver=bounded(SDL_GetGPUDeviceDriver(resources.device));
    if (observation.driver != "vulkan") { SDL_SetError("requested Vulkan driver was not selected"); return fail("driver"); }
    const auto props=SDL_GetGPUDeviceProperties(resources.device);
    if (props) {
        observation.device_name=bounded(SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_NAME_STRING,nullptr));
        observation.driver_name=bounded(SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING,nullptr));
        observation.driver_version=bounded(SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_DRIVER_VERSION_STRING,nullptr));
        observation.driver_info=bounded(SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_DRIVER_INFO_STRING,nullptr));
    } else observation.device_name=observation.driver_name=observation.driver_version=observation.driver_info="unknown";
    // Never parse the free-form device name. Exact known software driver IDs
    // are a conservative deny list. Forced devices otherwise remain unknown.
    // SDL's hardware filter includes virtual GPUs; this is not physical-device
    // identification or evidence of hardware acceleration.
    if (observation.driver_name == "llvmpipe" || observation.driver_name == "lavapipe" ||
        observation.driver_name == "SwiftShader driver") observation.adapter=Adapter::software;
    else if (observation.hardware_required) observation.adapter=Adapter::hardware;
    if (!(SDL_GetGPUShaderFormats(resources.device)&SDL_GPU_SHADERFORMAT_SPIRV) ||
        !SDL_GPUTextureSupportsFormat(resources.device,SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,
                                      SDL_GPU_TEXTURETYPE_2D,SDL_GPU_TEXTUREUSAGE_COLOR_TARGET)) {
        SDL_SetError("required SPIR-V or RGBA8 color target unsupported"); return fail("formats");
    }
    const auto assets=freej::gpu::shader_assets();
    resources.vertex=SDL_CreateGPUShader(resources.device,&assets[0].info);
    if (!resources.vertex) return fail("shader-create");
#ifdef FREEJ_GPU_TESTING
    if (fault == int(ProbeFault::shader)) SDL_SetError("injected shader creation failure");
    else
#endif
    resources.fragment=SDL_CreateGPUShader(resources.device,&assets[2].info);
    if (!resources.fragment) return fail("shader-create");
    const SDL_GPUVertexBufferDescription buffer_description{0,4*sizeof(float),SDL_GPU_VERTEXINPUTRATE_VERTEX,0};
    const SDL_GPUVertexAttribute attributes[]={{0,0,SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,0},{1,0,SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2,2*sizeof(float)}};
    const SDL_GPUColorTargetDescription color_description{SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM,{}};
    SDL_GPUGraphicsPipelineCreateInfo pipeline{};
    pipeline.vertex_shader=resources.vertex; pipeline.fragment_shader=resources.fragment;
    pipeline.vertex_input_state={&buffer_description,1,attributes,2};
    pipeline.primitive_type=SDL_GPU_PRIMITIVETYPE_TRIANGLELIST;
    pipeline.target_info={&color_description,1,SDL_GPU_TEXTUREFORMAT_INVALID,false};
    resources.pipeline=SDL_CreateGPUGraphicsPipeline(resources.device,&pipeline);
    if (!resources.pipeline) return fail("pipeline-create");
    SDL_GPUTextureCreateInfo texture{};
    texture.type=SDL_GPU_TEXTURETYPE_2D; texture.format=SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
    texture.usage=SDL_GPU_TEXTUREUSAGE_COLOR_TARGET; texture.width=7; texture.height=5;
    texture.layer_count_or_depth=1; texture.num_levels=1;
#ifdef FREEJ_GPU_TESTING
    if (fault == int(ProbeFault::target)) SDL_SetError("injected target creation failure");
    else
#endif
    resources.target=SDL_CreateGPUTexture(resources.device,&texture);
    if (!resources.target) return fail("target-create");
    const float vertices[]={-1,-1,0,0, 1,-1,1,0, 1,1,1,1, -1,-1,0,0, 1,1,1,1, -1,1,0,1};
    const SDL_GPUBufferCreateInfo vertex_info{SDL_GPU_BUFFERUSAGE_VERTEX,sizeof(vertices),0};
    resources.vertices=SDL_CreateGPUBuffer(resources.device,&vertex_info);
    const SDL_GPUTransferBufferCreateInfo upload_info{SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,sizeof(vertices),0};
    const SDL_GPUTransferBufferCreateInfo download_info{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,7*5*4,0};
    resources.upload=SDL_CreateGPUTransferBuffer(resources.device,&upload_info);
    resources.download=SDL_CreateGPUTransferBuffer(resources.device,&download_info);
    if (!resources.vertices || !resources.upload || !resources.download) return fail("buffers-create");
    void *mapped=SDL_MapGPUTransferBuffer(resources.device,resources.upload,false);
    if (!mapped) return fail("upload-map");
    std::memcpy(mapped,vertices,sizeof(vertices));
    SDL_UnmapGPUTransferBuffer(resources.device,resources.upload);
    resources.command=SDL_AcquireGPUCommandBuffer(resources.device);
    if (!resources.command) return fail("command-acquire");
    auto *copy=SDL_BeginGPUCopyPass(resources.command);
    if (!copy) return fail("copy-begin");
    const SDL_GPUTransferBufferLocation source{resources.upload,0};
    const SDL_GPUBufferRegion destination{resources.vertices,0,sizeof(vertices)};
    SDL_UploadToGPUBuffer(copy,&source,&destination,false);
    SDL_EndGPUCopyPass(copy);
    SDL_GPUColorTargetInfo target{};
    target.texture=resources.target; target.load_op=SDL_GPU_LOADOP_CLEAR; target.store_op=SDL_GPU_STOREOP_STORE;
    auto *render=SDL_BeginGPURenderPass(resources.command,&target,1,nullptr);
    if (!render) return fail("render-begin");
    SDL_BindGPUGraphicsPipeline(render,resources.pipeline);
    const SDL_GPUBufferBinding binding{resources.vertices,0};
    SDL_BindGPUVertexBuffers(render,0,&binding,1);
    const float transform[]={1,1,0,0};
    SDL_PushGPUVertexUniformData(resources.command,0,transform,sizeof(transform));
    for (int y=0;y<5;++y) for (int x=0;x<7;++x) {
        const auto bytes=expected(x,y);
        const float color[]={bytes[0]/255.f,bytes[1]/255.f,bytes[2]/255.f,bytes[3]/255.f};
        const SDL_Rect scissor{x,y,1,1};
        SDL_SetGPUScissor(render,&scissor);
        SDL_PushGPUFragmentUniformData(resources.command,0,color,sizeof(color));
        SDL_DrawGPUPrimitives(render,6,1,0,0);
    }
    SDL_EndGPURenderPass(render);
    copy=SDL_BeginGPUCopyPass(resources.command);
    if (!copy) return fail("download-begin");
    const SDL_GPUTextureRegion region{resources.target,0,0,0,0,0,7,5,1};
    const SDL_GPUTextureTransferInfo transfer{resources.download,0,7,5};
    SDL_DownloadFromGPUTexture(copy,&region,&transfer);
    SDL_EndGPUCopyPass(copy);
    // Submit consumes the command buffer even when it fails.
    auto *submitted=std::exchange(resources.command,nullptr);
    resources.fence=SDL_SubmitGPUCommandBufferAndAcquireFence(submitted);
    if (!resources.fence) return fail("submit");
#ifdef FREEJ_GPU_TESTING
    if (after_submit) after_submit(); // Held after actual submission, before completion observation.
#endif
    if (!SDL_WaitForGPUFences(resources.device,true,&resources.fence,1)) return fail("fence-wait");
    if (owner.stopping()) { SDL_SetError("GPU operation cancelled at submission boundary"); return fail("cancelled"); }
    mapped=SDL_MapGPUTransferBuffer(resources.device,resources.download,false);
    if (!mapped) return fail("download-map");
    std::memcpy(result.pixels.data(),mapped,result.pixels.size());
    SDL_UnmapGPUTransferBuffer(resources.device,resources.download);
#ifdef FREEJ_GPU_TESTING
    if (fault == int(ProbeFault::channels))
        for (size_t n=0;n<result.pixels.size();n+=4) std::swap(result.pixels[n],result.pixels[n+2]);
#endif
    for (int y=0;y<5;++y) for (int x=0;x<7;++x) {
        const auto bytes=expected(x,y);
        for (int c=0;c<4;++c) if (result.pixels[(y*7+x)*4+c] != bytes[c]) {
            if (!result.mismatches) { result.first_x=x; result.first_y=y; result.first_channel=c; }
            ++result.mismatches;
        }
    }
    if (result.mismatches) { SDL_SetError("7x5 RGBA8 shader readback mismatch"); return fail("compare"); }
    observation.state=ProbeState::ready; observation.stage="complete"; observation.draw_verified=true;
    return result;
}
ProbeResult run_owned(DeviceOwner &owner,Observation initial,int fault,const std::function<void()>& after_submit={}) {
    ProbeResult result;
    result.observation=std::move(initial);
    if (owner.state()!=DeviceState::ready) return result;
    const bool admitted=owner.operate(result.observation.generation,[&](SDL_GPUDevice *device) {
        Resources resources; resources.device=device;
        result=draw(owner,resources,std::move(result),fault,after_submit);
    });
    if (!admitted) { result.observation.state=ProbeState::failed; result.observation.stage="owner-dispatch"; }
    return result;
}
ProbeResult run(Mode mode,int fault) {
    ProbeResult result;
    if (mode==Mode::off) return result;
    if (!DeviceOwner::dispatch([&] {
        DeviceOwner owner;
        result=run_owned(owner,owner.start(mode),fault);
    })) { result.observation.state=ProbeState::failed; result.observation.stage="owner-dispatch"; }
    return result;
}
}
ProbeResult probe(Mode mode) { return run(mode,0); }
#ifdef FREEJ_GPU_TESTING
ProbeResult probe_with_fault(Mode mode,ProbeFault fault) { return run(mode,int(fault)); }
ProbeResult probe_owned_for_test(DeviceOwner &owner,Observation initial,const std::function<void()>& after_submit) {
    return run_owned(owner,std::move(initial),0,after_submit);
}
#endif
}
