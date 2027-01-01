#include "editor/play_gpu.h"
#include "editor/sequence_preview.h"
#include <atomic>
#include <barrier>
#include <iostream>
#include <stdexcept>
#include <thread>
using namespace freej_edit;
namespace {
unsigned constructions=0;
class Usable final:public ReviewGpu {
  void expect(const freej_engine::CompositionRequest&)override{}
  void poll()override{}
  Present prepare(const freej_engine::CompositionLease&)override{return Present::submitted;}
  Present present(SDL_Surface*,const SDL_FRect&)override{return Present::submitted;}
};
std::unique_ptr<ReviewGpu> usable(SDL_Window*){++constructions;return std::make_unique<Usable>();}
class SolidExport final : public ExportGpu {
  freej_engine::CompositionLease tick_;
  bool can_submit() const override { return !tick_; }
  bool submit(const freej_engine::CompositionLease &tick) override {
    if (!can_submit()) return false;
    tick_=tick;
    return true;
  }
  freej_engine::CompositionLease receive(Picture &picture,bool,const std::function<bool()> &) override {
    if (!tick_) return {};
    const auto &layout=tick_->prepared_views.front()->layout;
    picture.bytes.assign(std::size_t(layout.width)*layout.height*4,0);
    picture.nv12_stride=0;
    auto tick=std::move(tick_);
    return tick;
  }
  std::uint64_t submitted_draws() const override { return 0; }
};
std::atomic<unsigned> file_constructions=0;
std::unique_ptr<ExportGpu> solid_export(bool) {
  ++file_constructions;
  return std::make_unique<SolidExport>();
}
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}

void budget_policy() {
  using namespace freej_gpu;
  for (const auto *invalid : {"", "0", "1025", "192x", "-1", "18446744073709551616"})
    require(editor_resource_budget(invalid)==64*mib,"unknown device must retain the conservative default");
  require(editor_resource_budget("1")==mib && editor_resource_budget("192")==192*mib &&
          editor_resource_budget("1024")==1024*mib,"valid explicit editor budget");

  std::uint64_t bytes=0;
  require(!rgba_resource_bytes(UINT64_MAX,2,bytes) && !rgba_resource_bytes(1,UINT64_MAX,bytes) &&
          !rgba_resource_bytes(0,2160,bytes),"RGBA extent validation");
  bytes=UINT64_MAX-15;
  require(!add_upload_bytes(bytes,8) && !add_frame_bytes(bytes,8,true,true,false) &&
          bytes==UINT64_MAX-15,"accounting overflow must preserve the previous charge");
  bytes=0;
  require(add_upload_bytes(bytes,64,24) && bytes==112,"NV12 plane, transfer and RGBA sizes");

  Project project;
  project.sequence=true;
  SequenceLayout layout;
  layout.width=3840;
  layout.height=2160;
  SequenceClip clip;
  clip.id="uhd";clip.kind="video";clip.stream=0;clip.end=Rational(1);
  clip.source.streams={Json::Object{{"width",3840},{"height",2160}}};
  project.clips.push_back(clip);
  const auto reason=[&](auto limit,bool download=true) {
    return std::string_view(sequence_preview_reason(project,layout,false,download,limit));
  };
  constexpr std::uint64_t rgba=3840*2160*4, coordinates=3840*2*4;
  constexpr auto exact=5*rgba+2*coordinates;
  require(reason(default_resource_budget)=="editor-byte-budget","default admitted a UHD frame");
  require(reason(exact)=="none" && reason(exact-1)=="editor-byte-budget","UHD export working-set boundary");
  require(reason(exact-rgba,false)=="none" && reason(exact-rgba)=="editor-byte-budget","readback accounted separately");
  clip.id="hd";
  clip.at=Rational(1);
  clip.source.streams={Json::Object{{"width",1920},{"height",1080}}};
  project.clips.push_back(clip);
  require(reason(exact)=="none","sequential UHD and HD charged as overlapping");
  project.clips.back().at=Rational(1,2);
  require(reason(exact)=="editor-byte-budget","overlapping UHD and HD omitted a source");
}

void concurrent_exports(const std::filesystem::path &project,const std::filesystem::path &root) {
  auto a=load_project(project),b=load_project(project);
  std::barrier both(2);
  std::exception_ptr failure;
  Json gpu;
  std::jthread vulkan([&] {
    both.arrive_and_wait();
    try { gpu=render(a,root/"mock-vulkan.mkv",{},DeliveryPreset::reference,{GpuMode::vulkan,solid_export}); }
    catch (...) { failure=std::current_exception(); }
  });
  both.arrive_and_wait();
  const auto cpu=render(b,root/"concurrent-cpu.mkv",{},DeliveryPreset::reference,{GpuMode::off,solid_export});
  vulkan.join();
  if (failure) std::rethrow_exception(failure);
  require(std::get<std::string>(gpu.at("composition").value)=="vulkan" &&
          std::get<std::string>(cpu.at("composition").value)=="cpu" && file_constructions==1,
          "concurrent file requests did not retain their separate factory decisions");
}
}
int main(int argc,char **argv){
  budget_policy();
  for (const char *reason : {static_cast<const char *>(nullptr),"editor-effects"}) {
    for (auto mode : {GpuMode::automatic,GpuMode::off,GpuMode::presentation_only}) {
      require(!select_review_gpu(nullptr,{mode,usable},choose_editor_gpu(mode,true,reason)),
              "CPU selection constructed a GPU adapter");
    }
  }
  require(constructions==0,"CPU choice touched factory");
  const ReviewGpuOptions forced{GpuMode::vulkan,usable};
  require(bool(select_review_gpu(nullptr,forced,choose_editor_gpu(GpuMode::vulkan,true,nullptr))),
          "forced usable adapter lost");
  require(!select_review_gpu(nullptr,forced,choose_editor_gpu(GpuMode::vulkan,true,"editor-titles")) &&
          constructions==2,"forced driver diagnostic bypassed on ineligible input");
  try {
    select_review_gpu(nullptr,{GpuMode::vulkan},choose_editor_gpu(GpuMode::vulkan,false,nullptr));
    throw std::runtime_error("compiled-out Vulkan accepted");
  } catch (const Error &error) {
    require(error.code=="unavailable_capability" && error.field=="/gpu","wrong forced failure");
  }
  const auto auto_cpu=choose_editor_gpu(GpuMode::automatic,false,nullptr);
  require(!auto_cpu.unavailable && std::string_view(auto_cpu.reason)=="compiled-out","compiled-out auto not CPU");

  std::barrier both(2);
  std::atomic<bool> preview_ok=false;
  std::jthread preview([&] {
    both.arrive_and_wait();
    preview_ok=bool(select_review_gpu(nullptr,forced,choose_editor_gpu(*forced.mode,true,nullptr)));
  });
  both.arrive_and_wait();
  const auto direct3d=choose_editor_gpu(GpuMode::presentation_only,true,nullptr);
  require(!direct3d.use_vulkan && std::string_view(direct3d.reason)=="presentation-only",
          "presentation-only request activated GPU file composition");
  preview.join();
  require(preview_ok && constructions==3,"request options leaked across sessions");
  if (argc==3) concurrent_exports(argv[1],argv[2]);
  std::cout<<"editor policy controls passed, including concurrent presentation and Vulkan requests\n";
}
