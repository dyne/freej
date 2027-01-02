# Compilation capability only. Never run target code or discover runtime drivers.
set(FREEJ_GPU AUTO CACHE STRING "Compile private SDL GPU backend: AUTO, ON or OFF")
set_property(CACHE FREEJ_GPU PROPERTY STRINGS AUTO ON OFF)
if(NOT FREEJ_GPU MATCHES "^(AUTO|ON|OFF)$")
    message(FATAL_ERROR "FREEJ_GPU must be AUTO, ON or OFF")
endif()
# Native Linux uses a shared engine outside the strict static profile.
# Probe target headers only, including when cross-compiling for musl.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT FREEJ_STRICT_STATIC)
    include(CheckCXXSourceCompiles)
    check_cxx_source_compiles([=[
        #include <features.h>
        #ifndef __GLIBC__
        #error Not glibc
        #endif
        int main() { return 0; }
    ]=] FREEJ_TARGET_GLIBC)
endif()
foreach(feature IN ITEMS VULKAN EFFECTS)
    if(feature STREQUAL "VULKAN" OR FREEJ_WINDOWS_LITE OR
       (CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT FREEJ_STRICT_STATIC AND FREEJ_TARGET_GLIBC))
        set(default ON)
    else()
        set(default OFF)
    endif()
    set(FREEJ_GPU_${feature} ${default} CACHE STRING "Compile GPU ${feature}: ON or OFF")
    set_property(CACHE FREEJ_GPU_${feature} PROPERTY STRINGS ON OFF)
    if(NOT FREEJ_GPU_${feature} MATCHES "^(ON|OFF)$")
        message(FATAL_ERROR "FREEJ_GPU_${feature} must be ON or OFF")
    endif()
    set(FREEJ_GPU_${feature}_RESOLVED OFF)
endforeach()
set(FREEJ_GPU_RESOLVED OFF)
set(FREEJ_GPU_REASON "disabled by request")
if(NOT FREEJ_GPU STREQUAL "OFF")
    if(FREEJ_STRICT_STATIC)
        set(FREEJ_GPU_REASON "strict static remains CPU-only")
    elseif(CMAKE_SYSTEM_NAME MATCHES "^(WASI|Emscripten)$")
        set(FREEJ_GPU_REASON "this profile remains CPU-only")
    elseif(NOT FREEJ_GPU_VULKAN STREQUAL "ON")
        set(FREEJ_GPU_REASON "no shader format enabled (Vulkan disabled)")
    elseif(NOT TARGET PkgConfig::SDL)
        set(FREEJ_GPU_REASON "selected SDL target is unavailable")
    else()
        include(CheckCXXSourceCompiles)
        include(CMakePushCheckState)
        cmake_push_check_state(RESET)
        set(CMAKE_REQUIRED_LIBRARIES PkgConfig::SDL)
        # A cross toolchain may default to archive-only checks. This probe must
        # resolve SDL entry points, but it never executes the linked program.
        function(freej_probe_sdl_gpu)
            set(CMAKE_TRY_COMPILE_TARGET_TYPE EXECUTABLE)
            # Re-evaluate the selected target after SDK/header/linkage changes.
            unset(FREEJ_GPU_SDL_LINKS CACHE)
            check_cxx_source_compiles([=[
                #include <SDL3/SDL_gpu.h>
                int main() {
                    auto volatile create = &SDL_CreateGPUDevice;
                    auto volatile shader = &SDL_CreateGPUShader;
                    auto volatile pipeline = &SDL_CreateGPUGraphicsPipeline;
                    auto volatile compute = &SDL_CreateGPUComputePipeline;
                    auto volatile acquire = &SDL_AcquireGPUCommandBuffer;
                    auto volatile submit = &SDL_SubmitGPUCommandBuffer;
                    auto volatile download = &SDL_DownloadFromGPUTexture;
                    auto volatile download_buffer = &SDL_DownloadFromGPUBuffer;
                    auto volatile wait = &SDL_WaitForGPUFences;
                    return !(create && shader && pipeline && compute && acquire && submit && download && download_buffer && wait);
                }
            ]=] FREEJ_GPU_SDL_LINKS)
            set(FREEJ_GPU_SDL_LINKS "${FREEJ_GPU_SDL_LINKS}" PARENT_SCOPE)
        endfunction()
        freej_probe_sdl_gpu()
        cmake_pop_check_state()
        if(NOT FREEJ_GPU_SDL_LINKS)
            set(FREEJ_GPU_REASON "SDL GPU compile/link probe failed")
        else()
            include("${CMAKE_CURRENT_LIST_DIR}/ShaderAssets.cmake")
            freej_shader_inputs("${FREEJ_GPU_SHADER_DIRECTORY}" FREEJ_GPU_REASON)
            if(NOT FREEJ_GPU_REASON)
                set(FREEJ_GPU_RESOLVED ON)
                set(FREEJ_GPU_VULKAN_RESOLVED ON)
                set(FREEJ_GPU_EFFECTS_RESOLVED "${FREEJ_GPU_EFFECTS}")
                set(FREEJ_GPU_REASON "SDL GPU entry points and embedded shaders available")
            endif()
        endif()
    endif()
endif()
message(STATUS "FreeJ GPU requested=${FREEJ_GPU} resolved=${FREEJ_GPU_RESOLVED}: ${FREEJ_GPU_REASON}")
foreach(feature IN ITEMS VULKAN EFFECTS)
    message(STATUS "FreeJ GPU ${feature} requested=${FREEJ_GPU_${feature}} resolved=${FREEJ_GPU_${feature}_RESOLVED}")
endforeach()
message(STATUS "FreeJ GPU runtime availability: unprobed (build capability only)")
if(FREEJ_GPU STREQUAL "ON" AND NOT FREEJ_GPU_RESOLVED STREQUAL "ON")
    message(FATAL_ERROR "FREEJ_GPU=ON requires usable build inputs: ${FREEJ_GPU_REASON}")
endif()

function(freej_add_gpu_backend consumer)
    if(NOT FREEJ_GPU_RESOLVED STREQUAL "ON")
        return()
    endif()
    set(shader_output "${CMAKE_CURRENT_BINARY_DIR}/gpu/embedded.h")
    set(shader_inputs "${FREEJ_GPU_SHADER_DIRECTORY}/manifest.json")
    foreach(name IN ITEMS quad.vert texture.frag solid.frag placement.frag placement.vert present.frag transition.frag color.frag generate.frag blur.frag fusion.frag editor.frag)
        list(APPEND shader_inputs "${FREEJ_GPU_SHADER_DIRECTORY}/${name}"
            "${FREEJ_GPU_SHADER_DIRECTORY}/${name}.spv")
    endforeach()
    add_custom_command(OUTPUT "${shader_output}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/gpu"
        COMMAND "${CMAKE_COMMAND}" "-DFREEJ_SHADER_DIRECTORY=${FREEJ_GPU_SHADER_DIRECTORY}"
            "-DFREEJ_SHADER_OUTPUT=${shader_output}" -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ShaderAssets.cmake"
        DEPENDS ${shader_inputs} "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/ShaderAssets.cmake"
        VERBATIM)
    add_library(freej_gpu OBJECT "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../src/gpu/build_capabilities.cpp"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../src/gpu/shader_registry.cpp"
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../src/gpu/rgb_to_nv12.cpp" "${shader_output}")
    add_custom_target(freej_nv12_shader_check
        COMMAND "${CMAKE_COMMAND}" "-DFREEJ_NV12_ROOT=${CMAKE_CURRENT_FUNCTION_LIST_DIR}/.."
            -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/Nv12Shader.cmake"
        VERBATIM)
    add_dependencies(freej_gpu freej_nv12_shader_check)
    set_target_properties(freej_gpu PROPERTIES POSITION_INDEPENDENT_CODE ON
        CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
    target_compile_features(freej_gpu PRIVATE cxx_std_20)
    target_include_directories(freej_gpu PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/gpu")
    target_compile_definitions(freej_gpu PRIVATE
        FREEJ_GPU_VULKAN=$<BOOL:${FREEJ_GPU_VULKAN_RESOLVED}>
        FREEJ_GPU_EFFECTS=$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>)
    target_link_libraries(freej_gpu PRIVATE PkgConfig::SDL)
    target_link_libraries(${consumer} PRIVATE freej_gpu)
endfunction()
