# Isolated SDL-only qualification. Never linked into or enabled by the app.
function(freej_add_platform_fixture source_root)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(generated "${CMAKE_CURRENT_BINARY_DIR}/platform-fixture-assets")
    set(shaders "${source_root}/src/gpu/shaders")
    set(inputs "${shaders}/manifest.json" "${shaders}/portable.json")
    foreach(name IN ITEMS quad.vert texture.frag solid.frag placement.frag placement.vert present.frag
            transition.frag color.frag generate.frag blur.frag fusion.frag editor.frag)
        foreach(suffix IN ITEMS "" .spv .msl .hlsl .dxil)
            list(APPEND inputs "${shaders}/${name}${suffix}")
        endforeach()
    endforeach()
    add_custom_command(OUTPUT "${generated}/embedded.h" "${generated}/portable_embedded.h"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${generated}"
        COMMAND "${CMAKE_COMMAND}" "-DFREEJ_SHADER_DIRECTORY=${shaders}"
            "-DFREEJ_SHADER_OUTPUT=${generated}/embedded.h" -P "${source_root}/cmake/ShaderAssets.cmake"
        COMMAND "${Python3_EXECUTABLE}" -B "${source_root}/tools/gpu/portable_shaders.py"
            --root "${shaders}" --header "${generated}/portable_embedded.h"
        DEPENDS ${inputs} "${source_root}/cmake/ShaderAssets.cmake"
            "${source_root}/tools/gpu/portable_shaders.py" "${source_root}/tools/gpu/shaders.py"
        VERBATIM)
    add_executable(gpu-platform-fixture "${source_root}/tests/gpu/platform-fixture/main.cpp"
        "${source_root}/src/gpu/portable_registry.cpp" "${source_root}/src/gpu/shader_registry.cpp"
        "${generated}/embedded.h" "${generated}/portable_embedded.h")
    target_compile_features(gpu-platform-fixture PRIVATE cxx_std_20)
    target_include_directories(gpu-platform-fixture PRIVATE "${source_root}/src" "${generated}")
    target_link_libraries(gpu-platform-fixture PRIVATE PkgConfig::SDL)
    if(APPLE)
        set(default_driver metal)
    elseif(WIN32)
        set(default_driver direct3d12)
    else()
        set(default_driver vulkan)
    endif()
    set(FREEJ_PLATFORM_FIXTURE_DRIVER "${default_driver}" CACHE STRING "Explicit isolated fixture driver")
    option(FREEJ_PLATFORM_FIXTURE_REQUIRE_DRIVER "Fail qualification instead of skipping an unavailable driver" OFF)
    if(NOT FREEJ_PLATFORM_FIXTURE_DRIVER MATCHES "^(vulkan|metal|direct3d12)$")
        message(FATAL_ERROR "Fixture driver must be explicit vulkan, metal or direct3d12")
    endif()
    add_test(NAME gpu-platforms-selection COMMAND gpu-platform-fixture --selection-test)
    add_test(NAME gpu-platforms-apple COMMAND "${Python3_EXECUTABLE}" -B
        "${source_root}/tests/gpu/platform-fixture/check.py" "$<TARGET_FILE:gpu-platform-fixture>"
        "${FREEJ_PLATFORM_FIXTURE_DRIVER}" "${CMAKE_CURRENT_BINARY_DIR}/platform-fixture-results"
        "$<IF:$<BOOL:${FREEJ_PLATFORM_FIXTURE_REQUIRE_DRIVER}>,required,optional>")
    add_test(NAME gpu-platforms-fixture-inputs COMMAND "${Python3_EXECUTABLE}" -B
        "${source_root}/tests/gpu/platform-fixture/inputs.py" "${source_root}"
        "${CMAKE_CURRENT_BINARY_DIR}/platform-input-results")
    set_tests_properties(gpu-platforms-selection PROPERTIES TIMEOUT 10)
    set_tests_properties(gpu-platforms-apple PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77)
    set_tests_properties(gpu-platforms-fixture-inputs PROPERTIES TIMEOUT 120)
endfunction()
