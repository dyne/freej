# Check explicit GPU requests even when Blender is disabled or uses EGL.
# This distribution is deliberately CPU-only; file presence alone must never
# admit an unqualified backend or relax the strict static dependency policy.
get_filename_component(_freej_ray_source "${CMAKE_CURRENT_LIST_DIR}/../lib/ray" ABSOLUTE)
if(RAY_ENABLE_VK_IMPL)
    set(_freej_ray_missing)
    foreach(path IN ITEMS internal/RendererVK.h internal/RendererVK.cpp)
        if(NOT EXISTS "${_freej_ray_source}/${path}")
            list(APPEND _freej_ray_missing "${path}")
        endif()
    endforeach()
    list(JOIN _freej_ray_missing ", " _freej_ray_missing_text)
    message(FATAL_ERROR
        "Ray Vulkan unavailable: vendored Ray 791c093746ebda1bb2edcf103563c5c4915dc0bb is a CPU distribution. "
        "Missing required sources: [${_freej_ray_missing_text}]. "
        "GPU shaders, generated SPIR-V, SDK inputs and Vulkan target/loader wiring are not supplied. "
        "A separate pinned vendor update with complete redistribution notices and device ownership validation is required; "
        "strict static remains CPU-only. Use RAY_ENABLE_VK_IMPL=OFF (compatibility Blender uses EGL).")
endif()
if(RAY_ENABLE_DX_IMPL OR RAY_ENABLE_MTL_IMPL OR RAY_ENABLE_GPU_DEBUG OR RAY_ENABLE_PIX)
    message(FATAL_ERROR "FreeJ's vendored Ray supports CPU implementations only; GPU backends and SDK inputs are not supplied")
endif()
