#include "editor/play_gpu.h"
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
  std::vector<unsigned char> rgba_;
  std::uint64_t submitted_draws() const override { return 0; }
  const unsigned char *compose(const freej_engine::CompositionLease &,std::size_t bytes) override {
    rgba_.assign(bytes,0);
    return rgba_.data();
  }
};
std::atomic<unsigned> file_constructions=0;
std::unique_ptr<ExportGpu> solid_export() {
  ++file_constructions;
  return std::make_unique<SolidExport>();
}
void require(bool ok,const char* why){if(!ok)throw std::runtime_error(why);}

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
