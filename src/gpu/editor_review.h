#pragma once
#include "../editor/gpu_options.h"
namespace freej_gpu {
std::unique_ptr<freej_edit::ReviewGpu> create_editor_review(SDL_Window *window);
}
