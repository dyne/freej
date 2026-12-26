#pragma once
#include "sequence_preview.h"
#include <SDL3/SDL.h>
#include <functional>

namespace freej_edit {
// Private host adapter. The SDK keeps its CPU renderer and never acquires a
// device. Only the native executable installs this factory.
class ReviewGpu {
public:
  enum class Present { failed, deferred, submitted };
  virtual ~ReviewGpu()=default;
  virtual void expect(const freej_engine::CompositionRequest&)=0;
  virtual void poll()=0;
  virtual Present prepare(const freej_engine::CompositionLease&)=0;
  virtual Present present(SDL_Surface*,const SDL_FRect&)=0;
};
using ReviewGpuFactory=std::unique_ptr<ReviewGpu>(*)(SDL_Window*,const std::string&);
inline ReviewGpuFactory review_gpu_factory=nullptr;
inline std::unique_ptr<ReviewGpu> select_review_gpu(SDL_Window *window,const std::string &mode,bool eligible) {
  // No editor/review workload has shipped qualification data. Do this before
  // invoking even a usable factory; hardware discovery alone is insufficient.
  if(mode=="off" || mode=="auto")return {};
  if(review_gpu_factory && (eligible || mode=="vulkan"))return review_gpu_factory(window,mode);
  return {};
}
}
