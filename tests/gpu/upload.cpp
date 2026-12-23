#include "gpu/upload.h"
#include "gpu/device_owner.h"
#include "replay_fixture.h"
#include <blitter.h>
#include <soft_screen.h>
#include <fastmemcpy.h>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <cstring>
#include <limits>

using namespace freej_gpu;
using freej_gpu_test::require;
using freej_edit::Json;
namespace {
struct Capture {
  SDL_GPUDevice *device;
  SDL_GPUTransferBuffer *buffer = nullptr;
  SDL_GPUFence *fence = nullptr;
  SDL_GPUCommandBuffer *command = nullptr;
  unsigned width, height;
  Capture(SDL_GPUDevice *d, SDL_GPUTexture *texture, unsigned w, unsigned h)
      : device(d), width(w), height(h) {
    const SDL_GPUTransferBufferCreateInfo info{SDL_GPU_TRANSFERBUFFERUSAGE_DOWNLOAD, w*h*4, 0};
    buffer = SDL_CreateGPUTransferBuffer(device, &info);
    if (!buffer) throw std::runtime_error("download buffer");
    command = SDL_AcquireGPUCommandBuffer(device);
    if (!command) { SDL_ReleaseGPUTransferBuffer(device, buffer); buffer = nullptr; throw std::runtime_error("download command"); }
    auto *copy = SDL_BeginGPUCopyPass(command);
    if (!copy) { SDL_CancelGPUCommandBuffer(command); command = nullptr;
      SDL_ReleaseGPUTransferBuffer(device, buffer); buffer = nullptr; throw std::runtime_error("download pass"); }
    const SDL_GPUTextureRegion source{texture, 0, 0, 0, 0, 0, w, h, 1};
    const SDL_GPUTextureTransferInfo target{buffer, 0, w, h};
    SDL_DownloadFromGPUTexture(copy, &source, &target);
    SDL_EndGPUCopyPass(copy);
    auto *submitted = command; command = nullptr;
    fence = SDL_SubmitGPUCommandBufferAndAcquireFence(submitted);
    if (!fence) { SDL_ReleaseGPUTransferBuffer(device, buffer); buffer = nullptr; throw std::runtime_error("download submit"); }
  }
  ~Capture() {
    if (command) SDL_CancelGPUCommandBuffer(command);
    if (fence) { SDL_WaitForGPUFences(device, true, &fence, 1); SDL_ReleaseGPUFence(device, fence); }
    if (buffer) SDL_ReleaseGPUTransferBuffer(device, buffer);
  }
  void write(const std::filesystem::path &path) {
    require(SDL_WaitForGPUFences(device, true, &fence, 1), "download wait");
    const auto *pixels = static_cast<const char *>(SDL_MapGPUTransferBuffer(device, buffer, false));
    require(pixels, "download map");
    std::ofstream output(path, std::ios::binary);
    output.write(pixels, width*height*4);
    SDL_UnmapGPUTransferBuffer(device, buffer);
    require(bool(output), "write capture");
  }
};

std::vector<unsigned char> raster(unsigned w, unsigned h, unsigned pitch, unsigned seed,
    PixelEncoding encoding, bool reverse = false, int changed_row = -1) {
  std::vector<unsigned char> result(7 + std::size_t(pitch)*h, 0xa7);
  for (unsigned y=0; y<h; ++y) for (unsigned x=0; x<w; ++x) {
    const unsigned r=(17+19*x+11*y+seed*3+(int(y)==changed_row ? 37:0))&255;
    const unsigned g=(31+7*x+29*y+seed*5)&255, b=(211+23*x+3*y+seed*7)&255;
    const unsigned a=(x*13+y*17+seed*23)&255;
    auto *p = result.data()+7+(reverse ? h-1-y:y)*pitch+x*4;
    if (encoding==PixelEncoding::native_argb_word) {
      const std::uint32_t word=(a<<24)|(r<<16)|(g<<8)|b;
      std::memcpy(p, &word, 4);
    } else if (encoding==PixelEncoding::rgba_bytes) { p[0]=r;p[1]=g;p[2]=b;p[3]=a; }
    else if (encoding==PixelEncoding::bgra_bytes) { p[0]=b;p[1]=g;p[2]=r;p[3]=a; }
    else { p[0]=a;p[1]=r;p[2]=g;p[3]=b; }
  }
  return result;
}
ImageKey key(std::uint64_t incarnation, std::uint64_t epoch, unsigned w=17, unsigned h=9, unsigned pitch=76) {
  return {incarnation, epoch, 1, {w,h,pitch,freej_engine::FrameFormat::rgba32}};
}
PixelRows rows(const std::vector<unsigned char> &data, unsigned h, unsigned pitch,
    PixelEncoding encoding, bool reverse=false) {
  return {data.data(), data.size(), 7+(reverse ? std::size_t(h-1)*pitch:0),
      reverse ? -std::int64_t(pitch):std::int64_t(pitch), encoding};
}
struct MovingTile : freej_gpu_test::Tile {
  using Tile::Tile;
  void settle() { deferred_calls->do_jobs(); }
};

Json run(SDL_GPUDevice *device, std::uint64_t epoch, const std::string &name, const std::filesystem::path &output) {
  UploadCounters counters;
  UploadCache cache(device, epoch, counters);
  unsigned controls = 0;
  if(name=="nv12") {
    for(unsigned mode=0;mode<4;++mode)for(unsigned crop=0;crop<2;++crop) {
      auto planes=std::make_shared<freej_media::Nv12>();
      planes->width=17;planes->height=9;planes->full=mode&1;planes->bt709=mode&2;
      planes->left=planes->top=planes->right=planes->bottom=crop;
      planes->y.resize(17*9);planes->uv.resize(18*5);
      for(unsigned y=0;y<9;++y)for(unsigned x=0;x<17;++x)
        planes->y[y*17+x]=(x*255/16+y*7)%256;
      for(unsigned y=0;y<5;++y)for(unsigned x=0;x<9;++x) {
        planes->uv[y*18+x*2]=(x*31+y*11)%256;
        planes->uv[y*18+x*2+1]=(255-x*23+y*19)%256;
      }
      freej_engine::FrameStore store;store.publish(store.prepare_planes(planes));
      const auto frame=store.acquire();
      FrozenDraw draw;draw.frame=frame;
      draw.image={frame->source_incarnation,epoch,frame->generation,frame->layout};
      const auto image=cache.get(draw);require(bool(image),image.reason);
      require(frame->pixels.empty(),"NV12 upload expanded CPU RGB");
      Capture capture(device,image.texture,frame->layout.width,frame->layout.height);
      capture.write(output/(std::to_string(mode)+"-"+std::to_string(crop)+".rgba"));
      auto cpu=freej_engine::FrameAccess::cpu(frame);
      require(cpu->pixels.size()==frame->layout.width*frame->layout.height && frame->pixels.empty(),
        "CPU fallback mutated plane lease");
      auto conflict=cache.get(draw.image,{cpu->pixels.data(),cpu->pixels.size()*4,0,
          std::int64_t(frame->layout.stride_bytes),PixelEncoding::native_argb_word});
      require(!conflict && std::string(conflict.reason)=="encoding-key-conflict","NV12/RGB key conflict");
      ++controls;
    }
    require(counters.nv12_uploads==8 && counters.nv12_conversions==8,"NV12 work counters");
    ResourceStats budget;budget.limit=1116;
    UploadCounters managed_counts;
    {
      UploadCache managed(device,epoch,managed_counts,&budget);
      auto planes=std::make_shared<freej_media::Nv12>();
      planes->width=17;planes->height=9;planes->y.assign(153,64);planes->uv.assign(90,128);
      freej_engine::FrameStore store;store.publish(store.prepare_planes(planes));
      auto frame=store.acquire();FrozenDraw first;first.frame=frame;
      first.image={frame->source_incarnation,epoch,frame->generation,frame->layout};
      auto held=managed.get(first);require(bool(held),held.reason);
      const auto texture=held.texture;
      auto next=std::make_shared<freej_engine::Frame>(*frame);++next->generation;
      FrozenDraw second;second.frame=next;second.image={next->source_incarnation,epoch,next->generation,next->layout};
      require(managed.estimate({second}).bytes==1116,"retained NV12 budget includes both textures and transfer");++controls;
      auto blocked=managed.get(second);
      require(!blocked && std::string(blocked.reason)=="byte-budget","held NV12 storage reused");++controls;
      require(managed.drain(),"NV12 release completion");
      blocked=managed.get(second);
      require(!blocked && std::string(blocked.reason)=="byte-budget",
        "completed fence released a held NV12 consumer");++controls;
      held={};
      require(managed.estimate({second}).bytes==0,"completed NV12 not reusable");++controls;
      auto recycled=managed.get(second);
      require(recycled && recycled.texture==texture && budget.peak_bytes==1116 && budget.allocations==3,
        "NV12 streaming allocations did not plateau");++controls;
      recycled={};require(managed.drain(),"NV12 managed drain");
    }
    require(budget.bytes==0 && budget.allocations==budget.releases && budget.fences==budget.fence_releases,
      "NV12 managed allocations/fences leaked");
  } else if (name=="invalid") {
    std::vector<unsigned char> data(700);
    const auto original = key(1,epoch);
    const auto input = PixelRows{data.data(),data.size(),0,76,PixelEncoding::rgba_bytes};
    auto reject = [&](ImageKey image, PixelRows pixels, const char *reason) {
      const auto result=cache.get(image,pixels);
      require(!result && std::string(result.reason)==reason, reason); ++controls;
    };
    auto image=original; image.layout.width=0; reject(image,input,"invalid-image");
    image=original; image.layout.height=0; reject(image,input,"invalid-image");
    image=original; image.generation=0; reject(image,input,"invalid-image");
    auto pixels=input; pixels.data=nullptr; reject(original,pixels,"invalid-image");
    pixels=input; pixels.stride=64; reject(original,pixels,"invalid-stride");
    pixels=input; pixels.stride=72; reject(original,pixels,"invalid-stride");
    pixels=input; pixels.size=100; reject(original,pixels,"row-bounds");
    pixels=input; pixels.stride=-76; reject(original,pixels,"row-bounds");
    pixels=input; pixels.first_row=std::numeric_limits<std::size_t>::max(); reject(original,pixels,"row-overflow");
    image=original; image.layout.height=4; image.layout.stride_bytes=static_cast<std::size_t>(std::uint64_t(1)<<63);
    pixels=input; pixels.stride=std::numeric_limits<std::int64_t>::min(); reject(image,pixels,"row-overflow");
    image=original; image.layout.width=std::numeric_limits<unsigned>::max(); reject(image,input,"size-overflow");
    image=original; image.layout.height=std::numeric_limits<unsigned>::max(); reject(image,input,"size-overflow");
    pixels=input; pixels.encoding=static_cast<PixelEncoding>(999); reject(original,pixels,"invalid-encoding");
    image=original; image.layout.format=static_cast<freej_engine::FrameFormat>(999); reject(image,input,"invalid-format");
    pixels=input; pixels.encoding=PixelEncoding::bgra_bytes; reject(original,pixels,"format-encoding-mismatch");
    image=original; ++image.epoch; reject(image,input,"stale-epoch");
    require(!cache.get(FrozenDraw{}), "CPU-only snapshot admitted"); ++controls;
    auto frame=std::make_shared<freej_engine::Frame>();
    frame->layout=original.layout; frame->generation=1; frame->source_incarnation=2;
    frame->pixels.resize(17*9);
    FrozenDraw malformed; malformed.frame=frame; malformed.image=original;
    const auto wrong_key=cache.get(malformed);
    require(!wrong_key && std::string(wrong_key.reason)=="snapshot-key-mismatch", "snapshot key not checked");
    ++controls;
    require(counters.texture_allocations==0 && counters.transfer_allocations==0 &&
        counters.upload_record.calls==0 && counters.upload_bytes==0 && counters.cache_hits==0,
        "invalid input caused driver mutation");
  } else if (name=="motion") {
    SoftScreen screen;
    require(screen.init(400,300,32), "motion screen");
    MovingTile tile(1,17,9,false);
    require(screen.add_layer(&tile), "motion attach");
    tile.publish(0);
    std::unique_ptr<Capture> first;
    SDL_GPUTexture *initial = nullptr;
    ImageKey initial_key;
    for (unsigned tick=0; tick<120; ++tick) {
      tile.set_position(tick,tick/2); tile.settle();
      const auto snapshot=freeze_layers(screen,epoch);
      require(snapshot.size()==1 && snapshot[0].geometry.x==int(tick), "motion snapshot");
      const auto texture=cache.get(snapshot[0]);
      require(bool(texture), texture.reason);
      if (!tick) {
        initial=texture.texture; initial_key=snapshot[0].image;
        first=std::make_unique<Capture>(device,texture.texture,17,9);
      } else require(texture.texture==initial && snapshot[0].image==initial_key, "motion uploaded again");
    }
    require(counters.upload_record.calls==1 && counters.upload_bytes==612 && counters.cache_hits==119,
        "120-tick transfer counters");
    tile.publish(1);
    const auto snapshot=freeze_layers(screen,epoch);
    screen.rem_layer(&tile);
    const auto changed=cache.get(snapshot[0]);
    require(bool(changed) && changed.texture!=initial, "content storage reused while referenced");
    Capture last(device,changed.texture,17,9);
    first->write(output/"initial.rgba"); last.write(output/"changed.rgba");
    ++controls;
  } else if (name=="sources") {
    SoftScreen screen;
    require(screen.init(30,20,32), "sources screen");
    auto first=std::make_unique<MovingTile>(1,17,9,false);
    auto second=std::make_unique<MovingTile>(2,17,9,false);
    require(screen.add_layer(first.get()) && screen.add_layer(second.get()), "sources attach");
    first->publish(0); second->publish(0);
    const auto snapshot=freeze_layers(screen,epoch);
    require(snapshot.size()==2 && snapshot[0].image.generation==snapshot[1].image.generation &&
        snapshot[0].image.incarnation!=snapshot[1].image.incarnation, "sources snapshot identities");
    screen.rem_layer(first.get()); screen.rem_layer(second.get());
    first.reset(); second.reset();
    SDL_GPUTexture *previous=nullptr;
    for (unsigned source=1; source<=2; ++source) {
      auto texture=cache.get(snapshot[source-1]);
      require(bool(texture), texture.reason);
      require(texture.texture!=previous, "same generation aliased two sources");
      previous=texture.texture;
      Capture capture(device,texture.texture,17,9);
      capture.write(output/("source"+std::to_string(source)+".rgba"));
      ++controls;
    }
    require(counters.upload_record.calls==2, "same generation aliased two sources");
  } else if (name=="changed-row") {
    auto data=raster(17,9,76,3,PixelEncoding::native_argb_word);
    auto image=key(1,epoch);
    const auto old=cache.get(image,rows(data,9,76,PixelEncoding::native_argb_word));
    require(bool(old), old.reason);
    Capture first(device,old.texture,17,9);
    data=raster(17,9,76,3,PixelEncoding::native_argb_word,false,4);
    ++image.generation;
    const auto changed=cache.get(image,rows(data,9,76,PixelEncoding::native_argb_word));
    require(bool(changed) && changed.texture!=old.texture, "pending texture overwritten");
    Capture last(device,changed.texture,17,9);
    first.write(output/"initial.rgba"); last.write(output/"changed.rgba");
    ++controls;
  } else if (name=="padded" || name=="one-pixel") {
    const unsigned w=name=="padded" ? 17:1, h=name=="padded" ? 9:1, pitch=(w+2)*4;
    unsigned incarnation=1;
    for (const auto encoding : {PixelEncoding::native_argb_word,PixelEncoding::rgba_bytes,
        PixelEncoding::bgra_bytes,PixelEncoding::argb_bytes}) for (const bool reverse : {false,true}) {
      const auto data=raster(w,h,pitch,3,encoding,reverse);
      const auto original=data;
      auto image=key(incarnation,epoch,w,h,pitch);
      if (encoding==PixelEncoding::bgra_bytes) image.layout.format=freej_engine::FrameFormat::bgra32;
      if (encoding==PixelEncoding::argb_bytes) image.layout.format=freej_engine::FrameFormat::argb32;
      const auto texture=cache.get(image,rows(data,h,pitch,encoding,reverse));
      require(bool(texture), texture.reason);
      if (incarnation==1) {
        auto conflict=rows(data,h,pitch,PixelEncoding::rgba_bytes,reverse);
        const auto rejected=cache.get(image,conflict);
        require(!rejected && std::string(rejected.reason)=="encoding-key-conflict", "conflicting encoding reused key");
        ++controls;
      }
      require(data==original, "upload changed borrowed input/padding");
      Capture capture(device,texture.texture,w,h);
      capture.write(output/(std::to_string(incarnation++)+".rgba"));
      ++controls;
    }
  } else throw std::runtime_error("unknown case");
  require(cache.drain(), "upload drain");
  std::vector<std::string> property_names;
  const auto properties_id=SDL_GetGPUDeviceProperties(device);
  require(properties_id && SDL_EnumerateProperties(properties_id,
      [](void *user,SDL_PropertiesID,const char *name) {
        static_cast<std::vector<std::string>*>(user)->emplace_back(name);
      },&property_names),"public GPU device properties");
  Json::Array public_properties;
  for(const auto &name:property_names)
    public_properties.emplace_back(Json::Object{{"name",name},{"type",int(SDL_GetPropertyType(properties_id,name.c_str()))}});
  return Json::Object{{"case",name},{"controls",int(controls)},
    {"sdl_version",SDL_GetVersion()},{"public_device_properties",std::move(public_properties)},
    {"upload_calls",double(counters.upload_record.calls)},{"upload_record_ns",double(counters.upload_record.ns)},
    {"upload_bytes",double(counters.upload_bytes)},{"cache_hits",double(counters.cache_hits)},
    {"texture_allocations",double(counters.texture_allocations)},
    {"nv12_uploads",double(counters.nv12_uploads)},{"nv12_conversions",double(counters.nv12_conversions)},
    {"transfer_allocations",double(counters.transfer_allocations)}};
}
}

int main(int argc, char **argv) {
  if (argc!=3) return 2;
  try {
    find_best_memcpy();
    DeviceOwner owner;
    const auto observation=owner.start(Mode::vulkan);
    if (owner.state()!=DeviceState::ready) {
      std::cerr << observation.stage << ' ' << observation.error << '\n';
      return observation.state==ProbeState::no_device || observation.state==ProbeState::missing_loader ? 77:1;
    }
    const std::filesystem::path output(argv[2]);
    std::filesystem::create_directories(output);
    const bool admitted=owner.operate(observation.generation,[&](SDL_GPUDevice *device) {
      const auto result=run(device,observation.generation,argv[1],output);
      std::ofstream report(output/"counters.json"); report << result.dump() << '\n';
      require(bool(report), "write counters");
      std::cout << "driver=" << SDL_GetGPUDeviceDriver(device) << " epoch=" << observation.generation << '\n';
    });
    require(admitted && owner.retire(), "owner admission/retirement");
    std::cout << "PASS " << argv[1] << '\n';
    return 0;
  } catch (const std::exception &error) {
    std::cerr << "FAIL " << error.what() << ": " << SDL_GetError() << '\n'; return 1;
  }
}
