#include "gpu/placement_pipeline.h"
#include "gpu/portable_registry.h"
#include <SDL3/SDL.h>
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {
using Byte=std::uint8_t;
constexpr int sw=17,sh=9,w=21,h=13;
constexpr std::array<Byte,4> background={31,67,103,149};
void checked(bool value) {if(!value)throw std::runtime_error(SDL_GetError());}
void write(const std::filesystem::path& path,const std::vector<Byte>& bytes) {
    std::ofstream out(path,std::ios::binary);
    out.write(reinterpret_cast<const char*>(bytes.data()),static_cast<std::streamsize>(bytes.size()));
    if(!out)throw std::runtime_error("cannot retain fixture pixels");
}
struct Resources {
    Resources() {textures.reserve(3);transfers.reserve(2);}
    SDL_GPUDevice* device=nullptr;
    SDL_GPUShader *vertex=nullptr,*fragment=nullptr;
    SDL_GPUGraphicsPipeline* pipeline=nullptr;
    SDL_GPUSampler* sampler=nullptr;
    SDL_GPUCommandBuffer* command=nullptr;
    SDL_GPUFence* fence=nullptr;
    std::vector<SDL_GPUTexture*> textures;
    std::vector<SDL_GPUTransferBuffer*> transfers;
    ~Resources() {
        if(command)SDL_CancelGPUCommandBuffer(command);
        if(fence)SDL_ReleaseGPUFence(device,fence);
        for(auto* value:transfers)SDL_ReleaseGPUTransferBuffer(device,value);
        for(auto* value:textures)SDL_ReleaseGPUTexture(device,value);
        if(sampler)SDL_ReleaseGPUSampler(device,sampler);
        if(pipeline)SDL_ReleaseGPUGraphicsPipeline(device,pipeline);
        if(fragment)SDL_ReleaseGPUShader(device,fragment);
        if(vertex)SDL_ReleaseGPUShader(device,vertex);
        if(device)SDL_DestroyGPUDevice(device);
    }
    SDL_GPUTexture* texture(int width,int height,SDL_GPUTextureUsageFlags usage) {
        SDL_GPUTextureCreateInfo info{};
        info.type=SDL_GPU_TEXTURETYPE_2D;info.format=SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM;
        info.width=width;info.height=height;info.layer_count_or_depth=1;info.num_levels=1;info.usage=usage;
        auto* result=SDL_CreateGPUTexture(device,&info);checked(result);textures.push_back(result);return result;
    }
    SDL_GPUTransferBuffer* transfer(SDL_GPUTransferBufferUsage usage,unsigned size) {
        const SDL_GPUTransferBufferCreateInfo info{usage,size,0};
        auto* result=SDL_CreateGPUTransferBuffer(device,&info);checked(result);transfers.push_back(result);return result;
    }
};
std::vector<Byte> source_pixels() {
    std::vector<Byte> result(sw*sh*4);
    for(int y=0;y<sh;++y)for(int x=0;x<sw;++x) {
        const std::array<Byte,4> pixel={Byte(17+11*x+3*y),Byte(31+7*x+13*y),Byte(211-9*x-5*y),Byte(x*255/(sw-1))};
        std::copy(pixel.begin(),pixel.end(),result.begin()+(y*sw+x)*4);
    }
    return result;
}
unsigned selection_test() {
    unsigned controls=0;
    for(const char* driver:{"vulkan","metal","direct3d12"}) {
        const auto format=freej::gpu::fixture_format(driver);
        const auto assets=freej::gpu::portable_shader_assets(format);
        checked(assets.size()==12);
        checked(freej::gpu::placement_shader_pair_valid(assets[4],assets[3]));++controls;
        auto reject=[&](auto vertex,auto fragment) {
            if(freej::gpu::placement_shader_pair_valid(vertex,fragment))throw std::runtime_error("invalid placement shader pair accepted");
            ++controls;
        };
        auto v=assets[4],f=assets[3];
        v.info.stage=SDL_GPU_SHADERSTAGE_FRAGMENT;reject(v,f);v=assets[4];
        f.info.num_samplers=1;reject(v,f);f=assets[3];
        f.info.num_uniform_buffers=2;reject(v,f);f=assets[3];
        f.info.code_size=1;reject(v,f);f=assets[3];
        v.info.code_size=1;reject(v,f);v=assets[4];
        f.info.code=assets[2].info.code;reject(v,f);f=assets[3];
        f.info.code=assets[4].info.code;reject(v,f);f=assets[3];
        v.info.code_size=0;reject(v,f);v=assets[4];
        std::vector<Uint8> copied(v.info.code,v.info.code+v.info.code_size);
        v.info.code=copied.data();reject(v,f);v=assets[4];
        f.info.entrypoint="bad";reject(v,f);f=assets[3];
        f.info.format=SDL_GPU_SHADERFORMAT_INVALID;reject(v,f);
    }
    for(const char* driver:{"auto","off","bogus","Metal",""}) {
        checked(freej::gpu::fixture_format(driver)==SDL_GPU_SHADERFORMAT_INVALID);++controls;
    }
    checked(freej::gpu::portable_shader_assets(SDL_GPU_SHADERFORMAT_INVALID).empty());++controls;
    return controls;
}
int draw(const std::string& driver,const std::string& name,const std::filesystem::path& root,const std::string& fault) {
    const auto format=freej::gpu::fixture_format(driver);
    if(format==SDL_GPU_SHADERFORMAT_INVALID)throw std::runtime_error("explicit fixture driver required: vulkan, metal or direct3d12");
    const auto assets=freej::gpu::portable_shader_assets(format);
    auto vertex=assets[4],fragment=assets[3];
    if(fault=="missing-stage")fragment={};
    if(fault=="bad-layout")fragment.info.num_samplers=1;
    if(!freej::gpu::placement_shader_pair_valid(vertex,fragment)) {
        std::cerr<<"driver="<<driver<<" stage=shader-interface draws=0 unavailable\n";return 2;
    }
    if(!SDL_Init(SDL_INIT_VIDEO)) {
        std::cerr<<"driver="<<driver<<" stage=video-init draws=0 unavailable error="<<SDL_GetError()<<'\n';return 77;
    }
    struct Quit {~Quit(){SDL_Quit();}} quit;
    Resources r;
    r.device=SDL_CreateGPUDevice(format,false,driver.c_str());
    if(!r.device) {
        std::cerr<<"driver="<<driver<<" stage=device-create draws=0 unavailable error="<<SDL_GetError()<<'\n';return 77;
    }
    const char* actual=SDL_GetGPUDeviceDriver(r.device);
    if(!actual || driver!=actual)throw std::runtime_error("wrong SDL GPU driver returned");
    const auto props=SDL_GetGPUDeviceProperties(r.device);
    std::cout<<"driver="<<actual<<" device="<<SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_NAME_STRING,"unknown")
        <<" driver-name="<<SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_DRIVER_NAME_STRING,"unknown")
        <<" driver-info="<<SDL_GetStringProperty(props,SDL_PROP_GPU_DEVICE_DRIVER_INFO_STRING,"unknown")<<'\n';
    r.vertex=SDL_CreateGPUShader(r.device,&vertex.info);checked(r.vertex);
    r.fragment=SDL_CreateGPUShader(r.device,&fragment.info);checked(r.fragment);
    r.pipeline=freej::gpu::create_placement_pipeline(r.device,r.vertex,r.fragment);checked(r.pipeline);
    SDL_GPUSamplerCreateInfo sample{};
    sample.address_mode_u=sample.address_mode_v=sample.address_mode_w=SDL_GPU_SAMPLERADDRESSMODE_CLAMP_TO_EDGE;
    r.sampler=SDL_CreateGPUSampler(r.device,&sample);checked(r.sampler);
    auto* source=r.texture(sw,sh,SDL_GPU_TEXTUREUSAGE_SAMPLER);
    auto* previous=r.texture(w,h,SDL_GPU_TEXTUREUSAGE_SAMPLER);
    auto* target=r.texture(w,h,SDL_GPU_TEXTUREUSAGE_COLOR_TARGET);
    const auto pixels=source_pixels();
    std::vector<Byte> before(w*h*4);
    for(size_t at=0;at<before.size();at+=4)std::copy(background.begin(),background.end(),before.begin()+at);
    auto* upload=r.transfer(SDL_GPU_TRANSFERBUFFERUSAGE_UPLOAD,static_cast<unsigned>(pixels.size()+before.size()));
    auto* download=r.transfer(SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD,w*h*4);
    auto* mapped=static_cast<Byte*>(SDL_MapGPUTransferBuffer(r.device,upload,false));checked(mapped);
    std::memcpy(mapped,pixels.data(),pixels.size());std::memcpy(mapped+pixels.size(),before.data(),before.size());
    SDL_UnmapGPUTransferBuffer(r.device,upload);
    r.command=SDL_AcquireGPUCommandBuffer(r.device);checked(r.command);
    auto* copy=SDL_BeginGPUCopyPass(r.command);checked(copy);
    const SDL_GPUTextureTransferInfo source_info{upload,0,sw,sh},before_info{upload,sw*sh*4,w,h};
    const SDL_GPUTextureRegion source_region{source,0,0,0,0,0,sw,sh,1},before_region{previous,0,0,0,0,0,w,h,1};
    SDL_UploadToGPUTexture(copy,&source_info,&source_region,false);
    SDL_UploadToGPUTexture(copy,&before_info,&before_region,false);SDL_EndGPUCopyPass(copy);
    const bool crop=name=="crop",alpha=name=="alpha";
    const int dx=crop?-3:2,dy=crop?-2:1;
    SDL_GPUColorTargetInfo color{};color.texture=target;color.load_op=SDL_GPU_LOADOP_CLEAR;color.store_op=SDL_GPU_STOREOP_STORE;
    color.clear_color={background[0]/255.f,background[1]/255.f,background[2]/255.f,background[3]/255.f};
    auto* render=SDL_BeginGPURenderPass(r.command,&color,1,nullptr);checked(render);
    SDL_BindGPUGraphicsPipeline(render,r.pipeline);
    const float transform[]={2.f*sw/w,-2.f*sh/h,2.f*dx/w-1.f,1.f-2.f*dy/h};
    SDL_PushGPUVertexUniformData(r.command,0,transform,sizeof(transform));
    std::array<std::int32_t,20> uniforms{};
    uniforms[0]=dx+(fault=="crop-offset"?1:0);uniforms[1]=dy;uniforms[10]=sw;uniforms[11]=sh;
    uniforms[12]=alpha?2:0;uniforms[14]=255;
    SDL_PushGPUFragmentUniformData(r.command,0,uniforms.data(),sizeof(uniforms));
    const SDL_Rect scissor{std::max(dx,0),std::max(dy,0),std::min(w,dx+sw)-std::max(dx,0),std::min(h,dy+sh)-std::max(dy,0)};
    SDL_SetGPUScissor(render,&scissor);
    const SDL_GPUTextureSamplerBinding bindings[]={{source,r.sampler},{previous,r.sampler}};
    SDL_BindGPUFragmentSamplers(render,0,bindings,2);SDL_DrawGPUPrimitives(render,6,1,0,0);SDL_EndGPURenderPass(render);
    copy=SDL_BeginGPUCopyPass(r.command);checked(copy);
    const SDL_GPUTextureRegion target_region{target,0,0,0,0,0,w,h,1};
    const SDL_GPUTextureTransferInfo output_info{download,0,w,h};
    SDL_DownloadFromGPUTexture(copy,&target_region,&output_info);SDL_EndGPUCopyPass(copy);
    r.fence=SDL_SubmitGPUCommandBufferAndAcquireFence(std::exchange(r.command,nullptr));checked(r.fence);
    checked(SDL_WaitForGPUFences(r.device,true,&r.fence,1));
    mapped=static_cast<Byte*>(SDL_MapGPUTransferBuffer(r.device,download,false));checked(mapped);
    std::vector<Byte> actual_pixels(mapped,mapped+w*h*4);SDL_UnmapGPUTransferBuffer(r.device,download);
    if(fault=="channels")for(size_t at=0;at<actual_pixels.size();at+=4)std::swap(actual_pixels[at],actual_pixels[at+2]);
    if(fault=="origin")for(int y=0;y<h/2;++y)for(int x=0;x<w*4;++x)std::swap(actual_pixels[y*w*4+x],actual_pixels[(h-1-y)*w*4+x]);
    auto expected=before;
    for(int y=0;y<h;++y)for(int x=0;x<w;++x) {
        const int sx=x-dx,sy=y-dy;
        if(sx<0 || sx>=sw || sy<0 || sy>=sh)continue;
        const auto src=(sy*sw+sx)*4,dst=(y*w+x)*4;
        for(int channel=0;channel<4;++channel) {
            const int value=channel==3?255:pixels[src+channel];
            expected[dst+channel]=alpha?Byte((value*pixels[src+3]+background[channel]*(255-pixels[src+3]))/255):Byte(value);
        }
    }
    std::filesystem::create_directories(root);
    write(root/(name+".rgba"),actual_pixels);write(root/(name+".expected.rgba"),expected);
    size_t mismatches=0,first=0;unsigned maximum=0;
    for(size_t at=0;at<expected.size();++at)if(expected[at]!=actual_pixels[at]) {
        if(!mismatches)first=at;
        ++mismatches;maximum=std::max(maximum,unsigned(std::abs(int(expected[at])-actual_pixels[at])));
    }
    std::cout<<"case="<<name<<" draws=1 downloads=1 pixels="<<w*h<<" mismatches="<<mismatches
        <<" maximum="<<maximum<<" first="<<(first/4)%w<<','<<(first/4)/w<<','<<first%4
        <<" format="<<format<<" width="<<w<<" height="<<h<<'\n';
    return mismatches?1:0;
}
}
int main(int argc,char** argv) {
    try {
        if(argc==2 && std::string(argv[1])=="--selection-test") {
            std::cout<<"portable selection: "<<selection_test()<<" controls passed\n";return 0;
        }
        if(argc!=4 && argc!=5)throw std::runtime_error("usage: gpu-platform-fixture DRIVER corner|alpha|crop OUTPUT [channels|origin|crop-offset|missing-stage|bad-layout]");
        const std::string name=argv[2],fault=argc==5?argv[4]:"";
        if(name!="corner" && name!="alpha" && name!="crop")throw std::runtime_error("unknown fixture case");
        if(fault!="" && fault!="channels" && fault!="origin" && fault!="crop-offset" && fault!="missing-stage" && fault!="bad-layout")throw std::runtime_error("unknown fixture fault");
        return draw(argv[1],name,argv[3],fault);
    } catch(const std::exception& error) {std::cerr<<"platform fixture failed: "<<error.what()<<'\n';return 2;}
}
