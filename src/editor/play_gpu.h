#pragma once
#include "gpu_options.h"
#include "sequence_preview.h"
#include <SDL3/SDL.h>

namespace freej_edit {
// Native hosts can supply a review compositor before opening a window.
class ReviewGpu {
public:
  enum class Present { failed, deferred, submitted };
  virtual ~ReviewGpu()=default;
  virtual void expect(const freej_engine::CompositionRequest&)=0;
  virtual void poll()=0;
  virtual Present prepare(const freej_engine::CompositionLease&)=0;
  virtual Present present(SDL_Surface*,const SDL_FRect&)=0;
  virtual const char *failure_reason() const {return "review-submit";}
};

inline std::unique_ptr<ReviewGpu> select_review_gpu(SDL_Window *window,const ReviewGpuOptions &options,
                                                   const GpuChoice &choice) {
  if (choice.unavailable) throw Error("unavailable_capability","/gpu","editor GPU vulkan compiled out");
  if (options.mode!=GpuMode::vulkan) return {};
  // A forced presentation driver retains its startup diagnostic even when
  // the timeline content requires CPU composition.
  auto review=options.factory(window);
  if (choice.use_vulkan) return review;
  return {};
}
}
