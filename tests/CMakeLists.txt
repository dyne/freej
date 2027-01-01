find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_executable(portable-operations-driver gpu/portable_operations.cpp)
target_include_directories(portable-operations-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_compile_features(portable-operations-driver PRIVATE cxx_std_20)
foreach(operation_case IN ITEMS registry controls clocks pixels)
    add_test(NAME portable-operations-${operation_case} COMMAND portable-operations-driver ${operation_case})
endforeach()
add_executable(portable-graph-driver gpu/portable_graph.cpp)
target_include_directories(portable-graph-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_compile_features(portable-graph-driver PRIVATE cxx_std_20)
foreach(graph_case IN ITEMS fork repeated cpu-sink stale cycle history allocation)
    add_test(NAME portable-graph-${graph_case} COMMAND portable-graph-driver ${graph_case})
endforeach()
add_test(NAME reference-workload-identity COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/test-reference-workload.py")
set_tests_properties(reference-workload-identity PROPERTIES TIMEOUT 30)
add_test(NAME reference-workload-frames COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/test-reference-frames.py")
set_tests_properties(reference-workload-frames PROPERTIES TIMEOUT 45)
add_test(NAME workload-controls-contract COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/test-workload-controls.py")
set_tests_properties(workload-controls-contract PROPERTIES TIMEOUT 30)
add_test(NAME workload-attribution-contract COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/test-workload-attribution.py")
set_tests_properties(workload-attribution-contract PROPERTIES TIMEOUT 60)
add_executable(frame-ledger-driver show-replay/frame-ledger.cpp)
target_include_directories(frame-ledger-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_compile_features(frame-ledger-driver PRIVATE cxx_std_20)
target_link_libraries(frame-ledger-driver PRIVATE Threads::Threads)
foreach(ledger_case IN ITEMS nested handoff stopped boundaries missing crossing missing-crossings equal-clock late-counts sealed ambiguous invalid overflow counters stages backwards disabled)
    add_test(NAME frame-ledger-${ledger_case} COMMAND frame-ledger-driver ${ledger_case})
    set_tests_properties(frame-ledger-${ledger_case} PROPERTIES TIMEOUT 20)
endforeach()
add_executable(frame-diagnostics-driver show-replay/frame-diagnostics.cpp)
target_include_directories(frame-diagnostics-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_compile_features(frame-diagnostics-driver PRIVATE cxx_std_20)
target_link_libraries(frame-diagnostics-driver PRIVATE Threads::Threads)
add_executable(gpu-record-queue-driver gpu/record_queue.cpp)
target_include_directories(gpu-record-queue-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME gpu-record-queue COMMAND gpu-record-queue-driver)
set_tests_properties(gpu-record-queue PROPERTIES TIMEOUT 20)
if(NOT FREEJ_STRICT_STATIC AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(gpu-record-file-driver gpu/record_file.cpp "${PROJECT_SOURCE_DIR}/src/gpu/record_file.cpp")
    target_compile_definitions(gpu-record-file-driver PRIVATE FREEJ_GPU_TESTING)
    target_include_directories(gpu-record-file-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(gpu-record-file-driver PRIVATE freej_movie_dependencies)
    file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/gpu-record-file")
    add_test(NAME gpu-record-file COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/record_file.py"
        "$<TARGET_FILE:gpu-record-file-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-record-file")
    set_tests_properties(gpu-record-file PROPERTIES TIMEOUT 150)
    add_executable(gpu-vaapi-frames-driver gpu/vaapi_frames.cpp)
    target_include_directories(gpu-vaapi-frames-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(gpu-vaapi-frames-driver PRIVATE freej_movie_dependencies)
    add_test(NAME gpu-vaapi-frames COMMAND gpu-vaapi-frames-driver)
    set_tests_properties(gpu-vaapi-frames PROPERTIES TIMEOUT 20)
endif()
add_executable(gpu-decode-policy-driver gpu/decode_policy.cpp)
target_include_directories(gpu-decode-policy-driver PRIVATE "${PROJECT_BINARY_DIR}")
target_link_libraries(gpu-decode-policy-driver PRIVATE freej_movie_dependencies)
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(gpu-decode-policy-driver)
else()
    target_link_libraries(gpu-decode-policy-driver PRIVATE freej_movie_decoder)
endif()
add_test(NAME gpu-decode-policy COMMAND gpu-decode-policy-driver
    "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/movie-av.mov")
set_tests_properties(gpu-decode-policy PROPERTIES TIMEOUT 20
    ENVIRONMENT "FREEJ_MOVIE_DECODE=vaapi;FREEJ_MOVIE_DEVICE=fixture")
add_test(NAME gpu-decode-shader COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/decode_shader.py")
set_tests_properties(gpu-decode-shader PROPERTIES TIMEOUT 20)
add_executable(gpu-decode-planes-cpu-driver gpu/decode_planes_cpu.cpp)
target_include_directories(gpu-decode-planes-cpu-driver PRIVATE "${PROJECT_SOURCE_DIR}/src/include" "${PROJECT_BINARY_DIR}")
target_link_libraries(gpu-decode-planes-cpu-driver PRIVATE freej_movie_dependencies)
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(gpu-decode-planes-cpu-driver)
else()
    target_link_libraries(gpu-decode-planes-cpu-driver PRIVATE libfreej freej_movie_decoder)
endif()
add_test(NAME gpu-decode-planes-cpu COMMAND gpu-decode-planes-cpu-driver
    "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/movie-av.mov")
set_tests_properties(gpu-decode-planes-cpu PROPERTIES TIMEOUT 20)
add_test(NAME gpu-decode-api COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/decode_api.py"
    "${CMAKE_CXX_COMPILER}" "${SDL_INCLUDE_DIRS}" "${FFMPEG_INCLUDE_DIRS}" "${CMAKE_CURRENT_BINARY_DIR}/gpu-decode-api")
set_tests_properties(gpu-decode-api PROPERTIES TIMEOUT 30)
add_executable(gpu-decode-fallback-driver gpu/decode_fallback.cpp)
target_include_directories(gpu-decode-fallback-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(gpu-decode-fallback-driver)
else()
    target_sources(gpu-decode-fallback-driver PRIVATE "${PROJECT_SOURCE_DIR}/src/gpu/replay.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/snapshot.cpp")
    target_link_libraries(gpu-decode-fallback-driver PRIVATE libfreej)
endif()
add_test(NAME gpu-decode-fallback COMMAND gpu-decode-fallback-driver)
set_tests_properties(gpu-decode-fallback PROPERTIES TIMEOUT 20 ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(gpu-decode-admission-driver gpu/decode_admission.cpp)
    target_link_libraries(gpu-decode-admission-driver PRIVATE freej_movie_dependencies)
    if(FREEJ_STRICT_STATIC)
        freej_link_static_profile(gpu-decode-admission-driver)
    else()
        target_link_libraries(gpu-decode-admission-driver PRIVATE freej_movie_decoder)
    endif()
    target_link_options(gpu-decode-admission-driver PRIVATE "-Wl,--wrap=avcodec_receive_frame"
        "-Wl,--wrap=sws_getCachedContext")
    add_test(NAME gpu-decode-admission COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/decode_admission.py"
        "$<TARGET_FILE:gpu-decode-admission-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-decode-admission")
    set_tests_properties(gpu-decode-admission PROPERTIES TIMEOUT 90)
    add_executable(gpu-decode-staging-driver gpu/decode_staging.cpp)
    target_link_libraries(gpu-decode-staging-driver PRIVATE freej_movie_dependencies)
    if(FREEJ_STRICT_STATIC)
        freej_link_static_profile(gpu-decode-staging-driver)
    else()
        target_link_libraries(gpu-decode-staging-driver PRIVATE freej_movie_decoder)
    endif()
    target_link_options(gpu-decode-staging-driver PRIVATE "-Wl,--wrap=avcodec_receive_frame"
        "-Wl,--wrap=avcodec_send_packet" "-Wl,--wrap=av_hwframe_transfer_data"
        "-Wl,--wrap=avformat_open_input" "-Wl,--wrap=av_hwdevice_ctx_create")
    add_test(NAME gpu-decode-interop COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/decode_interop.py"
        "$<TARGET_FILE:gpu-decode-staging-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-decode-interop")
    set_tests_properties(gpu-decode-interop PROPERTIES TIMEOUT 30)
    add_test(NAME gpu-decode-midstream COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/decode_interop.py"
        "$<TARGET_FILE:gpu-decode-staging-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-decode-midstream" midstream)
    add_test(NAME gpu-decode-delayed-reference COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/decode_interop.py"
        "$<TARGET_FILE:gpu-decode-staging-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-decode-delayed-reference" delayed)
    set_tests_properties(gpu-decode-midstream gpu-decode-delayed-reference PROPERTIES TIMEOUT 30)
endif()
set(editor_lifetime_gpu_args)
add_executable(edit-lifetime-cpu-driver gpu/editor_lifetime.cpp)
target_include_directories(edit-lifetime-cpu-driver PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/include")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(edit-lifetime-cpu-driver)
else()
    target_link_libraries(edit-lifetime-cpu-driver PRIVATE libfreej)
endif()
if(FREEJ_GPU_VULKAN_RESOLVED)
    add_executable(gpu-edit-lifetime-driver gpu/editor_lifetime.cpp "${PROJECT_SOURCE_DIR}/src/gpu/editor_preview.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/resources.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/upload.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/device_owner.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/device_policy.cpp")
    target_compile_definitions(gpu-edit-lifetime-driver PRIVATE FREEJ_EDITOR_GPU FREEJ_GPU_TESTING)
    target_include_directories(gpu-edit-lifetime-driver PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/include")
    target_link_libraries(gpu-edit-lifetime-driver PRIVATE libfreej freej_gpu)
    set(editor_lifetime_gpu_args "$<TARGET_FILE:gpu-edit-lifetime-driver>")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
        target_link_libraries(gpu-edit-lifetime-driver PRIVATE "-Wl,--push-state,--no-as-needed"
            "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
    endif()
endif()
add_test(NAME gpu-edit-lifetime COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/editor_lifetime.py"
    "$<TARGET_FILE:edit-lifetime-cpu-driver>" "$<TARGET_FILE:freej>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-edit-lifetime" "${FREEJ_GPU}" ${editor_lifetime_gpu_args})
set_tests_properties(gpu-edit-lifetime PROPERTIES TIMEOUT 240)
set(editor_gpu_args)
add_executable(edit-offscreen-cpu-driver gpu/editor_preview.cpp)
target_include_directories(edit-offscreen-cpu-driver PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/include")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(edit-offscreen-cpu-driver)
else()
    target_link_libraries(edit-offscreen-cpu-driver PRIVATE libfreej)
endif()
if(FREEJ_GPU_VULKAN_RESOLVED)
    add_executable(gpu-edit-offscreen-driver gpu/editor_preview.cpp "${PROJECT_SOURCE_DIR}/src/gpu/editor_preview.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/resources.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/upload.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/device_owner.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/device_policy.cpp")
    target_compile_definitions(gpu-edit-offscreen-driver PRIVATE FREEJ_EDITOR_GPU)
    target_include_directories(gpu-edit-offscreen-driver PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/include")
    target_link_libraries(gpu-edit-offscreen-driver PRIVATE libfreej freej_gpu)
    set(editor_gpu_args "$<TARGET_FILE:gpu-edit-offscreen-driver>")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
        target_link_libraries(gpu-edit-offscreen-driver PRIVATE "-Wl,--push-state,--no-as-needed"
            "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
    endif()
endif()
add_test(NAME gpu-edit-offscreen COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/editor_preview.py"
    "$<TARGET_FILE:edit-offscreen-cpu-driver>" "$<TARGET_FILE:freej>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-edit-offscreen"
    "${FREEJ_FREI0R_BUNDLE}/modules" ${editor_gpu_args})
set_tests_properties(gpu-edit-offscreen PROPERTIES TIMEOUT 240)
set(editor_effects_expected "$<AND:$<BOOL:${FREEJ_GPU_VULKAN_RESOLVED}>,$<BOOL:${FREEJ_GPU_EFFECTS}>>")
set_property(TEST gpu-edit-offscreen APPEND PROPERTY ENVIRONMENT "FREEJ_EDITOR_TEST_EFFECTS=${editor_effects_expected}")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    set_property(TEST gpu-edit-offscreen APPEND PROPERTY ENVIRONMENT "FREEJ_EDITOR_TEST_SHARED_ENGINE=$<NOT:$<BOOL:${FREEJ_STRICT_STATIC}>>")
endif()
if(FREEJ_GPU_VULKAN_RESOLVED AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(gpu-editor-decode-driver gpu/editor_decode.cpp
        "${PROJECT_SOURCE_DIR}/src/gpu/editor_preview.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/resources.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/upload.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/device_owner.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/device_policy.cpp")
    set_target_properties(gpu-editor-decode-driver PROPERTIES ENABLE_EXPORTS TRUE)
    target_include_directories(gpu-editor-decode-driver PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/include")
    target_link_libraries(gpu-editor-decode-driver PRIVATE libfreej freej_gpu freej_movie_dependencies ${CMAKE_DL_LIBS})
    if(FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
        target_link_libraries(gpu-editor-decode-driver PRIVATE "-Wl,--push-state,--no-as-needed"
            "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
    endif()
    add_test(NAME gpu-editor-decode-seek COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/editor_decode.py"
        "$<TARGET_FILE:gpu-editor-decode-driver>" "$<TARGET_FILE:freej>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-editor-decode-seek"
        "${FREEJ_FREI0R_BUNDLE}/modules")
    set_tests_properties(gpu-editor-decode-seek PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77)
    add_executable(gpu-editor-export-ring-driver gpu/editor_export_ring.cpp "${PROJECT_SOURCE_DIR}/src/gpu/editor_export.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/editor_preview.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/resources.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/upload.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/device_owner.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/device_policy.cpp")
    target_compile_definitions(gpu-editor-export-ring-driver PRIVATE FREEJ_GPU_TESTING)
    target_include_directories(gpu-editor-export-ring-driver PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/include")
    target_link_libraries(gpu-editor-export-ring-driver PRIVATE libfreej freej_gpu)
    if(FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
        target_link_libraries(gpu-editor-export-ring-driver PRIVATE "-Wl,--push-state,--no-as-needed"
            "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
    endif()
    add_test(NAME gpu-editor-export-ring COMMAND gpu-editor-export-ring-driver)
    set_tests_properties(gpu-editor-export-ring PROPERTIES TIMEOUT 30 SKIP_RETURN_CODE 77 ENVIRONMENT "SDL_VIDEODRIVER=offscreen")
    add_library(gpu-editor-export-fault MODULE gpu/editor_export_fault.c)
    target_link_libraries(gpu-editor-export-fault PRIVATE freej_movie_dependencies ${CMAKE_DL_LIBS})
    add_test(NAME gpu-editor-export COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/gpu/editor_export.py"
        "$<TARGET_FILE:freej>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-editor-export"
        "${FFMPEG_libavcodec_VERSION}" "$<TARGET_FILE:gpu-editor-export-fault>")
    set_tests_properties(gpu-editor-export PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
    set_property(TEST gpu-editor-export APPEND PROPERTY ENVIRONMENT "FREEJ_EDITOR_TEST_EFFECTS=${editor_effects_expected}")
    add_test(NAME gpu-editor-nv12-export COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/gpu/editor_export.py"
        "$<TARGET_FILE:freej>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-editor-nv12-export"
        "${FFMPEG_libavcodec_VERSION}" "$<TARGET_FILE:gpu-editor-export-fault>" --nv12)
    set_tests_properties(gpu-editor-nv12-export PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
    add_test(NAME gpu-editor-budget COMMAND "${Python3_EXECUTABLE}" -B "${CMAKE_CURRENT_SOURCE_DIR}/gpu/editor_budget.py"
        "$<TARGET_FILE:freej>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-editor-budget")
    set_tests_properties(gpu-editor-budget PROPERTIES TIMEOUT 240 SKIP_RETURN_CODE 77)
endif()
add_executable(gpu-layout-driver gpu/layout.cpp)
target_include_directories(gpu-layout-driver PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/include")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(gpu-layout-driver)
else()
    target_link_libraries(gpu-layout-driver PRIVATE libfreej)
endif()
add_test(NAME gpu-layout COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/layout.py"
    "$<TARGET_FILE:gpu-layout-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-layout")
add_executable(color-scalar-driver gpu/color.cpp)
target_include_directories(color-scalar-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(color-scalar-driver)
else()
    target_link_libraries(color-scalar-driver PRIVATE freej_transition libfreej)
endif()
set(color_gpu_args)
if(FREEJ_GPU_VULKAN_RESOLVED)
    add_executable(gpu-color-driver gpu/color.cpp "${PROJECT_SOURCE_DIR}/src/gpu/color_gpu.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/resources.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/upload.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/device_owner.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/device_policy.cpp")
    target_compile_definitions(gpu-color-driver PRIVATE FREEJ_COLOR_GPU FREEJ_NATIVE_GPU_EFFECTS=$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>)
    target_include_directories(gpu-color-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(gpu-color-driver PRIVATE libfreej freej_gpu freej_transition)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
        target_link_libraries(gpu-color-driver PRIVATE "-Wl,--push-state,--no-as-needed"
            "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
    endif()
    set(color_gpu_args "$<TARGET_FILE:gpu-color-driver>")
endif()
add_test(NAME gpu-color COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/color.py"
    "$<TARGET_FILE:color-scalar-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-color" ${color_gpu_args})
set_tests_properties(gpu-color PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)
add_executable(spatial-scalar-driver gpu/spatial.cpp)
target_include_directories(spatial-scalar-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(spatial-scalar-driver)
else()
    target_link_libraries(spatial-scalar-driver PRIVATE freej_transition libfreej)
endif()
set(spatial_gpu_args)
if(FREEJ_GPU_VULKAN_RESOLVED)
    add_executable(gpu-spatial-driver gpu/spatial.cpp "${PROJECT_SOURCE_DIR}/src/gpu/spatial_gpu.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/resources.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/upload.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/device_owner.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/device_policy.cpp")
    target_compile_definitions(gpu-spatial-driver PRIVATE FREEJ_SPATIAL_GPU FREEJ_GPU_TESTING FREEJ_NATIVE_GPU_EFFECTS=$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>)
    target_include_directories(gpu-spatial-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(gpu-spatial-driver PRIVATE libfreej freej_gpu freej_transition)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
        target_link_libraries(gpu-spatial-driver PRIVATE "-Wl,--push-state,--no-as-needed"
            "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
    endif()
    set(spatial_gpu_args "$<TARGET_FILE:gpu-spatial-driver>")
endif()
add_test(NAME gpu-spatial COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/spatial.py"
    "$<TARGET_FILE:spatial-scalar-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-spatial" ${spatial_gpu_args})
set_tests_properties(gpu-spatial PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)
add_test(NAME gpu-convolution COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/convolution.py"
    "$<TARGET_FILE:spatial-scalar-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-convolution" ${spatial_gpu_args})
set_tests_properties(gpu-convolution PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)
add_test(NAME gpu-glow COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/glow.py"
    "$<TARGET_FILE:spatial-scalar-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-glow" ${spatial_gpu_args})
set_tests_properties(gpu-glow PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)
option(FREEJ_INSTALLED_GPU_PROBE "Build the test-only installed Linux GPU probe" OFF)
set(transition_fixture builtin)
if(NOT FREEJ_FREI0R_BUNDLED AND NOT FREEJ_STRICT_STATIC)
    add_library(transition-mixer-fixture MODULE show-replay/frei0r-fixture.c)
    target_include_directories(transition-mixer-fixture PRIVATE "${PROJECT_SOURCE_DIR}/src/include")
    target_compile_definitions(transition-mixer-fixture PRIVATE ID="transition-fixture" TITLE="Transition_fixture" KIND=2 MODEL=0)
    set(transition_fixture "$<TARGET_FILE:transition-mixer-fixture>")
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND NOT FREEJ_STRICT_STATIC)
    set(picture_graph_mode off)
    if(FREEJ_GPU_VULKAN_RESOLVED)
        set(picture_graph_mode vulkan)
    endif()
    add_executable(picture-observe-cpu-driver gpu/picture_observe_driver.cpp)
    target_include_directories(picture-observe-cpu-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(picture-observe-cpu-driver PRIVATE libfreej)
    if(FREEJ_USE_SYSTEM_MOZJS)
        target_link_libraries(picture-observe-cpu-driver PRIVATE "-Wl,--push-state,--no-as-needed"
            "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
    endif()
    add_test(NAME gpu-picture-observe COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/picture_observe_contract.py"
        "$<TARGET_FILE:picture-observe-cpu-driver>" "${PROJECT_SOURCE_DIR}/scripts/javascript/lib/picture.js"
        "${CMAKE_CURRENT_BINARY_DIR}/gpu-picture-observe" "$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>")
    set_tests_properties(gpu-picture-observe PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
    add_test(NAME gpu-graph COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/graph.py"
        "$<TARGET_FILE:freej>" "${PROJECT_SOURCE_DIR}/scripts/javascript/lib/picture.js"
        "${CMAKE_CURRENT_BINARY_DIR}/gpu-graph" "${picture_graph_mode}" "$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>" "${transition_fixture}")
    set_tests_properties(gpu-graph PROPERTIES TIMEOUT 300)
endif()
add_executable(transition-scalar-driver gpu/transition.cpp)
target_include_directories(transition-scalar-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(transition-scalar-driver)
else()
    target_link_libraries(transition-scalar-driver PRIVATE freej_transition libfreej)
endif()
if(FREEJ_FREI0R_BUNDLED)
    target_sources(transition-scalar-driver PRIVATE gpu/transition-fixture.c)
endif()
add_test(NAME transition-scalar COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/transition.py"
    "$<TARGET_FILE:transition-scalar-driver>" "${transition_fixture}" "${CMAKE_CURRENT_BINARY_DIR}/transition-scalar")
add_executable(gpu-policy-driver gpu/policy.cpp "${PROJECT_SOURCE_DIR}/src/gpu/device_policy.cpp")
add_executable(gpu-auto-matrix gpu/auto_matrix.cpp "${PROJECT_SOURCE_DIR}/src/gpu/device_policy.cpp")
target_include_directories(gpu-auto-matrix PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(gpu-auto-matrix)
else()
    target_link_libraries(gpu-auto-matrix PRIVATE libfreej)
endif()
add_test(NAME gpu-auto-matrix COMMAND gpu-auto-matrix)
set_tests_properties(gpu-auto-matrix PROPERTIES TIMEOUT 10)
add_test(NAME gpu-rollout-ci-controls COMMAND "${Python3_EXECUTABLE}" -OB
    "${CMAKE_CURRENT_SOURCE_DIR}/gpu/rollout-ci-controls.py")
set_tests_properties(gpu-rollout-ci-controls PROPERTIES TIMEOUT 10)
add_test(NAME gpu-renderer-matrix-controls COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/gpu/matrix-controls.py")
set_tests_properties(gpu-renderer-matrix-controls PROPERTIES TIMEOUT 10)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FREEJ_STRICT_STATIC AND FREEJ_WITH_CAIRO AND FREEJ_FREI0R_BUNDLED
        AND CMAKE_BUILD_TYPE STREQUAL "Release" AND EXISTS "${PROJECT_SOURCE_DIR}/.git")
    find_program(reference_git git NO_CACHE)
    if(reference_git)
        execute_process(COMMAND "${reference_git}" -C "${PROJECT_SOURCE_DIR}" rev-parse --show-toplevel
            RESULT_VARIABLE reference_git_status OUTPUT_VARIABLE reference_git_root
            OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
        file(REAL_PATH "${PROJECT_SOURCE_DIR}" reference_source_root)
        if(reference_git_status STREQUAL "0" AND reference_git_root STREQUAL reference_source_root)
            add_test(NAME gpu-reference-cost-counters COMMAND "${Python3_EXECUTABLE}" -B
                "${CMAKE_CURRENT_SOURCE_DIR}/gpu/rollout.py" cpu-reference --freej "$<TARGET_FILE:freej>"
                --profile ci --output "${CMAKE_CURRENT_BINARY_DIR}/gpu-reference-cost-counters")
            set_tests_properties(gpu-reference-cost-counters PROPERTIES TIMEOUT 120)
        endif()
    endif()
endif()
add_executable(gpu-editor-auto-driver gpu/editor_auto.cpp)
target_include_directories(gpu-editor-auto-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(gpu-editor-auto-driver)
else()
    target_link_libraries(gpu-editor-auto-driver PRIVATE libfreej)
endif()
add_test(NAME gpu-editor-auto COMMAND gpu-editor-auto-driver)
set_tests_properties(gpu-editor-auto PROPERTIES TIMEOUT 10)
add_executable(fusion-scalar-driver gpu/fusion.cpp)
target_include_directories(fusion-scalar-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(fusion-scalar-driver)
else()
    target_link_libraries(fusion-scalar-driver PRIVATE freej_transition libfreej)
endif()
if(FREEJ_FREI0R_BUNDLED)
    target_sources(fusion-scalar-driver PRIVATE gpu/transition-fixture.c)
endif()
set(fusion_gpu_args)
if(FREEJ_GPU_VULKAN_RESOLVED)
    add_executable(gpu-fusion-driver gpu/fusion.cpp "${PROJECT_SOURCE_DIR}/src/gpu/fusion_gpu.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/resources.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/upload.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/device_owner.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/device_policy.cpp")
    target_compile_definitions(gpu-fusion-driver PRIVATE FREEJ_FUSION_GPU FREEJ_GPU_TESTING FREEJ_NATIVE_GPU_EFFECTS=$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>)
    target_include_directories(gpu-fusion-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(gpu-fusion-driver PRIVATE libfreej freej_gpu freej_transition)
    if(FREEJ_FREI0R_BUNDLED)
        target_sources(gpu-fusion-driver PRIVATE gpu/transition-fixture.c)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
        target_link_libraries(gpu-fusion-driver PRIVATE "-Wl,--push-state,--no-as-needed"
            "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
    endif()
    set(fusion_gpu_args "$<TARGET_FILE:gpu-fusion-driver>")
endif()
add_test(NAME gpu-fusion COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/fusion.py"
    "$<TARGET_FILE:fusion-scalar-driver>" "${transition_fixture}" "${CMAKE_CURRENT_BINARY_DIR}/gpu-fusion" ${fusion_gpu_args})
set_tests_properties(gpu-fusion PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)
target_include_directories(gpu-policy-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME gpu-policy COMMAND gpu-policy-driver)
if(FREEJ_GPU_VULKAN_RESOLVED)
    if(UNIX AND NOT APPLE)
        find_package(X11 QUIET)
        if(X11_FOUND)
        if(FREEJ_INSTALLED_GPU_PROBE AND NOT FREEJ_STRICT_STATIC)
        add_library(ubuntu-vulkan-observe MODULE ubuntu-vulkan-observe.cpp)
        target_include_directories(ubuntu-vulkan-observe PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/include" "${PROJECT_BINARY_DIR}")
        target_include_directories(ubuntu-vulkan-observe SYSTEM PRIVATE
            "$<TARGET_PROPERTY:freej_dependencies,INTERFACE_INCLUDE_DIRECTORIES>")
        target_compile_options(ubuntu-vulkan-observe PRIVATE
            "$<TARGET_PROPERTY:freej_dependencies,INTERFACE_COMPILE_OPTIONS>")
        target_compile_definitions(ubuntu-vulkan-observe PRIVATE
            "$<TARGET_PROPERTY:freej_dependencies,INTERFACE_COMPILE_DEFINITIONS>")
        target_link_libraries(ubuntu-vulkan-observe PRIVATE ${CMAKE_DL_LIBS} X11::X11)
        add_test(NAME gpu-ubuntu-smoke COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/ubuntu-vulkan.py"
            --freej "$<TARGET_FILE:freej>" --observer "$<TARGET_FILE:ubuntu-vulkan-observe>"
            --scratch "${CMAKE_CURRENT_BINARY_DIR}/gpu-ubuntu-smoke")
        set_tests_properties(gpu-ubuntu-smoke PROPERTIES TIMEOUT 65 SKIP_RETURN_CODE 77)
        endif()
        add_executable(gpu-present-window-manager gpu/window_manager.cpp)
        target_link_libraries(gpu-present-window-manager PRIVATE X11::X11)
        add_executable(gpu-present-driver gpu/present.cpp
            "${PROJECT_SOURCE_DIR}/src/gpu/picture_graph.cpp" "${PROJECT_SOURCE_DIR}/src/picture_graph.cpp"
            "${PROJECT_SOURCE_DIR}/src/gpu/fusion_gpu.cpp"
            "${PROJECT_SOURCE_DIR}/src/gpu/color_gpu.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/spatial_gpu.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/transition_gpu.cpp"
            "${PROJECT_SOURCE_DIR}/src/gpu/live.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/replay.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/history.cpp"
            "${PROJECT_SOURCE_DIR}/src/gpu/placement.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/snapshot.cpp"
            "${PROJECT_SOURCE_DIR}/src/gpu/resources.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/upload.cpp"
            "${PROJECT_SOURCE_DIR}/src/gpu/device_owner.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/device_policy.cpp")
        target_include_directories(gpu-present-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
        target_compile_definitions(gpu-present-driver PRIVATE FREEJ_GPU_TESTING FREEJ_NATIVE_GPU_EFFECTS=$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>)
        target_link_libraries(gpu-present-driver PRIVATE libfreej freej_gpu freej_transition X11::X11 PkgConfig::SDL_TTF)
        if(FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
            target_link_libraries(gpu-present-driver PRIVATE "-Wl,--push-state,--no-as-needed"
                "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
        endif()
        add_test(NAME gpu-present COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/present.py"
            "$<TARGET_FILE:gpu-present-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-present" "$<TARGET_FILE:gpu-present-window-manager>")
        set_tests_properties(gpu-present PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)
        add_test(NAME gpu-decode-worker COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/gpu/decode_worker.py" "$<TARGET_FILE:gpu-present-driver>"
            "${CMAKE_CURRENT_BINARY_DIR}/gpu-decode-worker")
        set_tests_properties(gpu-decode-worker PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
        add_test(NAME gpu-decode-worker-policy COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/gpu/decode_worker_policy.py")
        set_tests_properties(gpu-decode-worker-policy PROPERTIES TIMEOUT 20)
        get_target_property(gpu_observe_sources gpu-present-driver SOURCES)
        list(REMOVE_ITEM gpu_observe_sources gpu/present.cpp)
        add_executable(gpu-auto-identity-driver gpu/auto_identity.cpp ${gpu_observe_sources})
        target_include_directories(gpu-auto-identity-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
        target_compile_definitions(gpu-auto-identity-driver PRIVATE FREEJ_GPU_TESTING FREEJ_NATIVE_GPU_EFFECTS=$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>)
        target_link_libraries(gpu-auto-identity-driver PRIVATE libfreej freej_gpu freej_transition X11::X11 PkgConfig::SDL_TTF)
        if(FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
            target_link_libraries(gpu-auto-identity-driver PRIVATE "-Wl,--push-state,--no-as-needed"
                "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
        endif()
        add_test(NAME gpu-auto-identity COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/auto_identity.py"
            "$<TARGET_FILE:gpu-auto-identity-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-auto-identity")
        set_tests_properties(gpu-auto-identity PROPERTIES TIMEOUT 30 SKIP_RETURN_CODE 77)
        add_executable(gpu-rollout-driver gpu/rollout.cpp "${PROJECT_SOURCE_DIR}/src/gpu/device_probe.cpp" ${gpu_observe_sources})
        if(FREEJ_FREI0R_BUNDLED)
            target_sources(gpu-rollout-driver PRIVATE gpu/rollout_effect.c)
            target_compile_definitions(gpu-rollout-driver PRIVATE FREEJ_ROLLOUT_BUNDLE)
            set(rollout_fixture builtin)
        else()
            add_library(gpu-rollout-effect MODULE gpu/rollout_effect.c)
            target_include_directories(gpu-rollout-effect PRIVATE "${PROJECT_SOURCE_DIR}/src/include")
            set(rollout_fixture "$<TARGET_FILE:gpu-rollout-effect>")
            add_dependencies(gpu-rollout-driver gpu-rollout-effect)
        endif()
        target_include_directories(gpu-rollout-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
        target_compile_definitions(gpu-rollout-driver PRIVATE FREEJ_GPU_TESTING FREEJ_NATIVE_GPU_EFFECTS=$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>)
        target_link_libraries(gpu-rollout-driver PRIVATE libfreej freej_gpu freej_transition X11::X11 PkgConfig::SDL_TTF)
        if(FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
            target_link_libraries(gpu-rollout-driver PRIVATE "-Wl,--push-state,--no-as-needed"
                "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
        endif()
        add_test(NAME gpu-rollout-compare COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/rollout.py"
            --driver "$<TARGET_FILE:gpu-rollout-driver>" --plugin "${rollout_fixture}"
            --output "${CMAKE_CURRENT_BINARY_DIR}/gpu-rollout-compare")
        set_tests_properties(gpu-rollout-compare PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
        if(FREEJ_WITH_BLENDER AND NOT FREEJ_STRICT_STATIC)
            add_executable(gpu-blender-compose-driver gpu/blender_compose.cpp ${gpu_observe_sources})
            target_include_directories(gpu-blender-compose-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
            target_compile_definitions(gpu-blender-compose-driver PRIVATE FREEJ_GPU_TESTING FREEJ_NATIVE_GPU_EFFECTS=$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>)
            target_link_libraries(gpu-blender-compose-driver PRIVATE libfreej freej_gpu freej_transition X11::X11 PkgConfig::SDL_TTF)
            if(FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
                target_link_libraries(gpu-blender-compose-driver PRIVATE "-Wl,--push-state,--no-as-needed"
                    "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
            endif()
            add_test(NAME gpu-blender-compose COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/blender_compose.py"
                "$<TARGET_FILE:gpu-blender-compose-driver>" "${CMAKE_CURRENT_SOURCE_DIR}/blender/triangle.glb" "${CMAKE_CURRENT_BINARY_DIR}/gpu-blender-compose")
            set_tests_properties(gpu-blender-compose PROPERTIES TIMEOUT 150)
        endif()
        if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
        get_target_property(record_fixture_sources freej SOURCES)
        set(record_fixture_absolute)
        foreach(record_source IN LISTS record_fixture_sources)
            if(IS_ABSOLUTE "${record_source}")
                list(APPEND record_fixture_absolute "${record_source}")
            else()
                list(APPEND record_fixture_absolute "${PROJECT_SOURCE_DIR}/src/${record_source}")
            endif()
        endforeach()
        add_executable(gpu-record-cli-fixture ${record_fixture_absolute})
        get_target_property(record_fixture_libraries freej LINK_LIBRARIES)
        get_target_property(record_fixture_includes freej INCLUDE_DIRECTORIES)
        target_link_libraries(gpu-record-cli-fixture PRIVATE ${record_fixture_libraries})
        target_include_directories(gpu-record-cli-fixture PRIVATE ${record_fixture_includes})
        target_compile_definitions(gpu-record-cli-fixture PRIVATE FREEJ_GPU_CLI_VULKAN=1 FREEJ_GPU_CLI_RECORDING=1 FREEJ_GPU_TESTING
            FREEJ_RECORDING_SOFTWARE_FIXTURE FREEJ_NATIVE_GPU_EFFECTS=$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>)
        file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/gpu-record-cli")
        add_test(NAME gpu-record-cli COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/record_cli.py"
            "$<TARGET_FILE:gpu-record-cli-fixture>" "$<TARGET_FILE:freej>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-record-cli")
        set_tests_properties(gpu-record-cli PROPERTIES TIMEOUT 150 ENVIRONMENT "SDL_AUDIODRIVER=dummy")
        endif()
        add_executable(gpu-graph-driver gpu/graph_driver.cpp ${gpu_observe_sources})
        target_include_directories(gpu-graph-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
        target_compile_definitions(gpu-graph-driver PRIVATE FREEJ_GPU_TESTING FREEJ_NATIVE_GPU_EFFECTS=$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>)
        target_link_libraries(gpu-graph-driver PRIVATE libfreej freej_gpu freej_transition X11::X11 PkgConfig::SDL_TTF)
        if(FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
            target_link_libraries(gpu-graph-driver PRIVATE "-Wl,--push-state,--no-as-needed"
                "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
        endif()
        if(TEST gpu-graph)
            set_property(TEST gpu-graph APPEND PROPERTY ENVIRONMENT "FREEJ_GPU_GRAPH_DRIVER=$<TARGET_FILE:gpu-graph-driver>")
        endif()
        if(TEST gpu-picture-observe)
        add_executable(gpu-picture-observe-driver gpu/picture_observe_driver.cpp ${gpu_observe_sources})
        target_include_directories(gpu-picture-observe-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
        target_compile_definitions(gpu-picture-observe-driver PRIVATE FREEJ_PICTURE_GPU FREEJ_GPU_TESTING FREEJ_NATIVE_GPU_EFFECTS=$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>)
        target_link_libraries(gpu-picture-observe-driver PRIVATE libfreej freej_gpu freej_transition X11::X11 PkgConfig::SDL_TTF)
        if(FREEJ_USE_SYSTEM_MOZJS)
            target_link_libraries(gpu-picture-observe-driver PRIVATE "-Wl,--push-state,--no-as-needed"
                "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
        endif()
        set_property(TEST gpu-picture-observe APPEND PROPERTY ENVIRONMENT "FREEJ_PICTURE_GPU_DRIVER=$<TARGET_FILE:gpu-picture-observe-driver>")
        endif()
        add_executable(gpu-multi-output-driver gpu/multi-output.cpp ${gpu_observe_sources})
        target_include_directories(gpu-multi-output-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
        target_compile_definitions(gpu-multi-output-driver PRIVATE FREEJ_GPU_TESTING FREEJ_NATIVE_GPU_EFFECTS=$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>)
        target_link_libraries(gpu-multi-output-driver PRIVATE libfreej freej_gpu freej_transition X11::X11 PkgConfig::SDL_TTF)
        if(FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
            target_link_libraries(gpu-multi-output-driver PRIVATE "-Wl,--push-state,--no-as-needed"
                "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
        endif()
        add_test(NAME gpu-multi-output COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/present.py"
            "$<TARGET_FILE:gpu-multi-output-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-multi-output" "$<TARGET_FILE:gpu-present-window-manager>")
        set_tests_properties(gpu-multi-output PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)
        add_executable(gpu-output-isolation-driver gpu/isolate.cpp ${gpu_observe_sources})
        target_include_directories(gpu-output-isolation-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
        target_compile_definitions(gpu-output-isolation-driver PRIVATE FREEJ_GPU_TESTING FREEJ_NATIVE_GPU_EFFECTS=$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>)
        target_link_libraries(gpu-output-isolation-driver PRIVATE libfreej freej_gpu freej_transition X11::X11 PkgConfig::SDL_TTF ${CMAKE_DL_LIBS})
        if(FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
            target_link_libraries(gpu-output-isolation-driver PRIVATE "-Wl,--push-state,--no-as-needed"
                "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
        endif()
        add_test(NAME gpu-output-isolation COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/present.py"
            "$<TARGET_FILE:gpu-output-isolation-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-output-isolation" "$<TARGET_FILE:gpu-present-window-manager>")
        set_tests_properties(gpu-output-isolation PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
            ENVIRONMENT "SDL_AUDIODRIVER=dummy;FREEJ_GPU_TEST_SCREEN=2200x1400x24")
        add_executable(gpu-observe-driver gpu/observe.cpp ${gpu_observe_sources})
        target_include_directories(gpu-observe-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
        target_compile_definitions(gpu-observe-driver PRIVATE FREEJ_GPU_TESTING FREEJ_NATIVE_GPU_EFFECTS=$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>)
        target_link_libraries(gpu-observe-driver PRIVATE libfreej freej_gpu freej_transition X11::X11 PkgConfig::SDL_TTF)
        if(FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
            target_link_libraries(gpu-observe-driver PRIVATE "-Wl,--push-state,--no-as-needed"
                "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
        endif()
        add_test(NAME gpu-observe COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/present.py"
            "$<TARGET_FILE:gpu-observe-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-observe" "$<TARGET_FILE:gpu-present-window-manager>")
        set_tests_properties(gpu-observe PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)
        add_executable(gpu-fallback-driver gpu/fallback.cpp ${gpu_observe_sources})
        target_include_directories(gpu-fallback-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
        target_compile_definitions(gpu-fallback-driver PRIVATE FREEJ_GPU_TESTING FREEJ_NATIVE_GPU_EFFECTS=$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>)
        target_link_libraries(gpu-fallback-driver PRIVATE libfreej freej_gpu freej_transition X11::X11 PkgConfig::SDL_TTF)
        if(FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
            target_link_libraries(gpu-fallback-driver PRIVATE "-Wl,--push-state,--no-as-needed"
                "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
        endif()
        set(gpu_fallback_provider)
        if(NOT FREEJ_FREI0R_BUNDLED AND FREEJ_FREI0R_BUNDLE)
            list(APPEND gpu_fallback_provider "${FREEJ_FREI0R_BUNDLE}/modules/brightness.so")
        endif()
        add_test(NAME gpu-fallback COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/fallback.py"
            "$<TARGET_FILE:gpu-fallback-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-fallback" "$<TARGET_FILE:gpu-present-window-manager>" "$<TARGET_FILE:freej>" ${gpu_fallback_provider})
        set_tests_properties(gpu-fallback PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77
            WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}" ENVIRONMENT "SDL_AUDIODRIVER=dummy")
        add_executable(gpu-show-live-driver gpu/show_live.cpp ${gpu_observe_sources}
            "${PROJECT_SOURCE_DIR}/src/gpu/show_live.cpp")
        target_compile_definitions(gpu-show-live-driver PRIVATE FREEJ_GPU_TESTING FREEJ_NATIVE_GPU_EFFECTS=$<BOOL:${FREEJ_GPU_EFFECTS_RESOLVED}>)
        target_include_directories(gpu-show-live-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
        target_link_libraries(gpu-show-live-driver PRIVATE libfreej freej_gpu freej_transition freej_mixer X11::X11)
        if(FREEJ_USE_SYSTEM_MOZJS)
            target_link_libraries(gpu-show-live-driver PRIVATE "-Wl,--push-state,--no-as-needed"
                "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
        endif()
        add_test(NAME gpu-show-live COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/present.py"
            "$<TARGET_FILE:gpu-show-live-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-show-live"
            "$<TARGET_FILE:gpu-present-window-manager>")
        set_tests_properties(gpu-show-live PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77)
        endif()
    endif()
    add_executable(gpu-placement-driver gpu/placement.cpp
        "${PROJECT_SOURCE_DIR}/src/gpu/placement.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/snapshot.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/resources.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/upload.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/device_owner.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/device_policy.cpp")
    target_include_directories(gpu-placement-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(gpu-placement-driver PRIVATE libfreej freej_gpu)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
        target_link_libraries(gpu-placement-driver PRIVATE "-Wl,--push-state,--no-as-needed"
            "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
    endif()
    add_test(NAME gpu-placement COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/placement.py"
        "$<TARGET_FILE:gpu-placement-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-placement")
    set_tests_properties(gpu-placement PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77)
    if(FREEJ_WITH_LUNASVG)
        add_test(NAME gpu-svg-reuse COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/placement.py"
            "$<TARGET_FILE:gpu-placement-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-svg-reuse" svg-reuse)
        add_test(NAME gpu-svg-motion COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/placement.py"
            "$<TARGET_FILE:gpu-placement-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-svg-motion" svg-motion)
        set_tests_properties(gpu-svg-reuse gpu-svg-motion PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77)
    endif()
    add_executable(gpu-blend-driver gpu/blend.cpp
        "${PROJECT_SOURCE_DIR}/src/gpu/placement.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/snapshot.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/resources.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/upload.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/device_owner.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/device_policy.cpp")
    target_compile_definitions(gpu-blend-driver PRIVATE FREEJ_GPU_TESTING)
    target_include_directories(gpu-blend-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(gpu-blend-driver PRIVATE libfreej freej_gpu)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
        target_link_libraries(gpu-blend-driver PRIVATE "-Wl,--push-state,--no-as-needed"
            "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
    endif()
    add_test(NAME gpu-blend-core COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/blend.py"
        "$<TARGET_FILE:gpu-blend-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-blend-core")
    set_tests_properties(gpu-blend-core PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)
    get_target_property(gpu_linear_sources gpu-blend-driver SOURCES)
    list(REMOVE_ITEM gpu_linear_sources gpu/blend.cpp)
    add_executable(gpu-linear-driver gpu/linear.cpp "${PROJECT_SOURCE_DIR}/src/gpu/history.cpp" ${gpu_linear_sources})
    target_compile_definitions(gpu-linear-driver PRIVATE FREEJ_GPU_TESTING)
    target_include_directories(gpu-linear-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(gpu-linear-driver PRIVATE libfreej freej_gpu)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
        target_link_libraries(gpu-linear-driver PRIVATE "-Wl,--push-state,--no-as-needed"
            "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
    endif()
    add_test(NAME gpu-linear COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/linear.py"
        "$<TARGET_FILE:gpu-linear-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-linear")
    set_tests_properties(gpu-linear PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)
    add_executable(gpu-transition-driver gpu/transition.cpp "${PROJECT_SOURCE_DIR}/src/gpu/transition_gpu.cpp" ${gpu_linear_sources})
    target_compile_definitions(gpu-transition-driver PRIVATE FREEJ_GPU_TESTING FREEJ_TRANSITION_GPU)
    target_include_directories(gpu-transition-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(gpu-transition-driver PRIVATE libfreej freej_gpu freej_transition)
    if(FREEJ_FREI0R_BUNDLED)
        target_sources(gpu-transition-driver PRIVATE gpu/transition-fixture.c)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
        target_link_libraries(gpu-transition-driver PRIVATE "-Wl,--push-state,--no-as-needed"
            "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
    endif()
    add_test(NAME gpu-transition COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/transition.py"
        "$<TARGET_FILE:transition-scalar-driver>" "${transition_fixture}" "${CMAKE_CURRENT_BINARY_DIR}/gpu-transition"
        "$<TARGET_FILE:gpu-transition-driver>")
    set_tests_properties(gpu-transition PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)
    add_executable(gpu-history-driver gpu/history.cpp "${PROJECT_SOURCE_DIR}/src/gpu/history.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/placement.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/snapshot.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/resources.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/upload.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/device_owner.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/device_policy.cpp")
    target_compile_definitions(gpu-history-driver PRIVATE FREEJ_GPU_TESTING)
    target_include_directories(gpu-history-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(gpu-history-driver PRIVATE libfreej freej_gpu)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
        target_link_libraries(gpu-history-driver PRIVATE "-Wl,--push-state,--no-as-needed"
            "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
    endif()
    add_test(NAME gpu-history COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/history.py"
        "$<TARGET_FILE:gpu-history-driver>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-history")
    set_tests_properties(gpu-history PROPERTIES TIMEOUT 90 SKIP_RETURN_CODE 77)
    set(gpu_cli_compiled vulkan)
else()
    set(gpu_cli_compiled none)
endif()
add_test(NAME gpu-policy-cli COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/gpu/policy-cli.py" "$<TARGET_FILE:freej>" "${gpu_cli_compiled}"
    "$<TARGET_FILE:gpu-editor-auto-driver>")
add_test(NAME gpu-policy-startup COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/gpu/policy-startup.py" "$<TARGET_FILE:freej>")
set_tests_properties(gpu-policy gpu-policy-cli gpu-policy-startup PROPERTIES TIMEOUT 30)
add_test(NAME gpu-probe COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/probe.py"
    "$<TARGET_FILE:freej>" "${gpu_cli_compiled}")
set_tests_properties(gpu-probe PROPERTIES TIMEOUT 60)
if(FREEJ_GPU_VULKAN_RESOLVED)
    add_executable(gpu-offscreen-driver gpu/offscreen.cpp "${PROJECT_SOURCE_DIR}/src/gpu/device_probe.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/device_owner.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/device_policy.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/resources.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/upload.cpp")
    target_compile_definitions(gpu-offscreen-driver PRIVATE FREEJ_GPU_TESTING)
    target_include_directories(gpu-offscreen-driver PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_SOURCE_DIR}/src/include")
    target_link_libraries(gpu-offscreen-driver PRIVATE freej_gpu PkgConfig::SDL)
    add_test(NAME gpu-offscreen COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/offscreen.py"
        "$<TARGET_FILE:gpu-offscreen-driver>" "$<TARGET_FILE:freej>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-offscreen")
    set_tests_properties(gpu-offscreen PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
    add_executable(gpu-lifetime-driver gpu/lifetime.cpp "${PROJECT_SOURCE_DIR}/src/gpu/device_probe.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/device_owner.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/device_policy.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/resources.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/upload.cpp")
    target_compile_definitions(gpu-lifetime-driver PRIVATE FREEJ_GPU_TESTING)
    target_include_directories(gpu-lifetime-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(gpu-lifetime-driver PRIVATE libfreej freej_gpu)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
        target_link_libraries(gpu-lifetime-driver PRIVATE "-Wl,--push-state,--no-as-needed"
            "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
    endif()
    add_test(NAME gpu-lifetime COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/lifetime.py" "$<TARGET_FILE:gpu-lifetime-driver>")
    set_tests_properties(gpu-lifetime PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
    add_executable(gpu-upload-driver gpu/upload.cpp "${PROJECT_SOURCE_DIR}/src/gpu/upload.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/snapshot.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/device_owner.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/device_policy.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/resources.cpp")
    target_include_directories(gpu-upload-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(gpu-upload-driver PRIVATE libfreej freej_gpu)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
        target_link_libraries(gpu-upload-driver PRIVATE "-Wl,--push-state,--no-as-needed"
            "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
    endif()
    foreach(upload_case one-pixel padded changed-row sources motion invalid)
        add_test(NAME gpu-upload-${upload_case} COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/gpu/upload.py" "$<TARGET_FILE:gpu-upload-driver>"
            ${upload_case} "${CMAKE_CURRENT_BINARY_DIR}/gpu-upload")
        set_tests_properties(gpu-upload-${upload_case} PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
    endforeach()
    add_test(NAME gpu-decode-planes COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/gpu/upload.py" "$<TARGET_FILE:gpu-upload-driver>"
        nv12 "${CMAKE_CURRENT_BINARY_DIR}/gpu-decode-planes")
    set_tests_properties(gpu-decode-planes PROPERTIES TIMEOUT 60 SKIP_RETURN_CODE 77)
    add_executable(gpu-retire-driver gpu/retire.cpp "${PROJECT_SOURCE_DIR}/src/gpu/resources.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/upload.cpp" "${PROJECT_SOURCE_DIR}/src/gpu/device_owner.cpp"
        "${PROJECT_SOURCE_DIR}/src/gpu/device_policy.cpp")
    target_compile_definitions(gpu-retire-driver PRIVATE FREEJ_GPU_TESTING)
    target_include_directories(gpu-retire-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(gpu-retire-driver PRIVATE libfreej freej_gpu)
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FREEJ_USE_SYSTEM_MOZJS AND NOT FREEJ_STRICT_STATIC)
        target_link_libraries(gpu-retire-driver PRIVATE "-Wl,--push-state,--no-as-needed"
            "$<TARGET_PROPERTY:PkgConfig::SYSTEM_MOZJS,INTERFACE_LINK_LIBRARIES>" "-Wl,--pop-state")
    endif()
    foreach(retire_case ring shared mixed draw-limit source-limit consumer budget allocation callbacks detach loss thread submit-failure wait-failure plateau long)
        add_test(NAME gpu-retire-${retire_case} COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/gpu/retire.py" "$<TARGET_FILE:gpu-retire-driver>"
            ${retire_case} "${CMAKE_CURRENT_BINARY_DIR}/gpu-retire")
        set_tests_properties(gpu-retire-${retire_case} PROPERTIES TIMEOUT 150 SKIP_RETURN_CODE 77)
    endforeach()
endif()
add_test(NAME gpu-configure COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/gpu/configure.py")
set_tests_properties(gpu-configure PROPERTIES TIMEOUT 120)
add_test(NAME gpu-shader-assets COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/gpu/shader-assets.py")
set_tests_properties(gpu-shader-assets PROPERTIES TIMEOUT 30)
add_test(NAME gpu-platforms-formats COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/gpu/platform_formats.py")
set_tests_properties(gpu-platforms-formats PROPERTIES TIMEOUT 30)
add_executable(gpu-windows-policy gpu/windows_policy.cpp)
target_include_directories(gpu-windows-policy PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME gpu-platforms-windows COMMAND gpu-windows-policy)
set_tests_properties(gpu-platforms-windows PROPERTIES TIMEOUT 10)
add_test(NAME gpu-platforms-windows-smoke COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/gpu/windows_smoke.py")
set_tests_properties(gpu-platforms-windows-smoke PROPERTIES TIMEOUT 10)
include("${CMAKE_CURRENT_SOURCE_DIR}/windows/pacing.cmake")
if(NOT CMAKE_CROSSCOMPILING)
    add_test(NAME gpu-platforms-multiply COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/gpu/platform_multiply.py" "${CMAKE_CXX_COMPILER}")
    set_tests_properties(gpu-platforms-multiply PROPERTIES TIMEOUT 30)
endif()
if(FREEJ_GPU_RESOLVED STREQUAL "ON")
    include("${PROJECT_SOURCE_DIR}/cmake/PlatformFixture.cmake")
    freej_add_platform_fixture("${PROJECT_SOURCE_DIR}")
    add_executable(gpu-shader-linked gpu/shader-linked.cpp)
    target_include_directories(gpu-shader-linked PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(gpu-shader-linked PRIVATE freej_gpu PkgConfig::SDL)
    add_test(NAME gpu-shader-linked COMMAND gpu-shader-linked)
    set_tests_properties(gpu-shader-linked PROPERTIES TIMEOUT 10)
    add_executable(gpu-nv12-planes-driver gpu/nv12-planes.cpp)
    target_include_directories(gpu-nv12-planes-driver PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_BINARY_DIR}")
    target_link_libraries(gpu-nv12-planes-driver PRIVATE freej_gpu PkgConfig::SDL PkgConfig::FFMPEG)
    add_test(NAME gpu-nv12-planes COMMAND gpu-nv12-planes-driver)
    set_tests_properties(gpu-nv12-planes PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)
endif()
set(freej_show_provider_arguments)
if(NOT FREEJ_FREI0R_BUNDLED AND FREEJ_FREI0R_BUNDLE)
    list(APPEND freej_show_provider_arguments --plugin "${FREEJ_FREI0R_BUNDLE}/modules/brightness.so")
endif()
set(frame_diagnostics_renderer cpu-fallback-compiled-out)
if(FREEJ_GPU_VULKAN_RESOLVED)
    set(frame_diagnostics_renderer unverified)
endif()
foreach(diagnostics_case IN ITEMS unit show)
    add_test(NAME frame-diagnostics-${diagnostics_case} COMMAND "${Python3_EXECUTABLE}" -B
        "${CMAKE_CURRENT_SOURCE_DIR}/test-frame-diagnostics.py" "$<TARGET_FILE:freej>"
        "$<TARGET_FILE:frame-diagnostics-driver>" ${diagnostics_case}
        --cairo "$<BOOL:${FREEJ_WITH_CAIRO}>" --renderer "${frame_diagnostics_renderer}"
        --backend "${FREEJ_FREI0R_BACKEND_RESOLVED}" --platform "${CMAKE_SYSTEM_NAME}"
        ${freej_show_provider_arguments})
    set_tests_properties(frame-diagnostics-${diagnostics_case} PROPERTIES TIMEOUT 120)
endforeach()
add_executable(image-contours-test image-contours.cpp "${PROJECT_SOURCE_DIR}/src/image_analysis.cpp")
target_include_directories(image-contours-test PRIVATE "${PROJECT_SOURCE_DIR}/src/include")
add_test(NAME image-contours COMMAND image-contours-test)
set_tests_properties(image-contours PROPERTIES TIMEOUT 30)
if(FREEJ_WITH_CAIRO)
    add_test(NAME image-analysis COMMAND "${Python3_EXECUTABLE}"
        "${PROJECT_SOURCE_DIR}/tests/image-analysis.py" "$<TARGET_FILE:freej>")
    set_tests_properties(image-analysis PROPERTIES TIMEOUT 90)
endif()
add_test(NAME windows-show COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/windows/show.py"
    --freej "$<TARGET_FILE:freej>" --platform linux --backend "${FREEJ_FREI0R_BACKEND_RESOLVED}"
    ${freej_show_provider_arguments}
    --scratch "${CMAKE_CURRENT_BINARY_DIR}/windows-show")
set_tests_properties(windows-show PROPERTIES TIMEOUT 90)
add_test(NAME workload-controls-matrix COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/workload-controls.py" --freej "$<TARGET_FILE:freej>"
    --cairo "$<BOOL:${FREEJ_WITH_CAIRO}>" --platform "${CMAKE_SYSTEM_NAME}")
set_tests_properties(workload-controls-matrix PROPERTIES TIMEOUT 900)
if(FREEJ_WITH_BLENDER)
    set(blender_installed_expect on)
else()
    set(blender_installed_expect off)
endif()
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_test(NAME blender-installed-show COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/blender/installed-show.py"
        --build "${PROJECT_BINARY_DIR}" --expect "${blender_installed_expect}"
        --libdir "${CMAKE_INSTALL_LIBDIR}" --allow-unavailable-isolation)
    set_tests_properties(blender-installed-show PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
endif()
add_test(NAME blender-vendor-manifest COMMAND "${Python3_EXECUTABLE}"
    "${PROJECT_SOURCE_DIR}/lib/threepp/extract.py")
add_test(NAME gpu-blender-audit COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/gpu/blender_audit.py" "${CMAKE_COMMAND}")
set_tests_properties(gpu-blender-audit PROPERTIES TIMEOUT 20)
if(FREEJ_BLENDER_RAY)
    add_executable(blender-ray-smoke blender/ray-smoke.cpp)
    target_include_directories(blender-ray-smoke PRIVATE "${PROJECT_SOURCE_DIR}/src"
        "$<TARGET_PROPERTY:freej_blender_playback,INTERFACE_INCLUDE_DIRECTORIES>")
    freej_link_static_profile(blender-ray-smoke)
    add_test(NAME blender-ray-smoke COMMAND blender-ray-smoke "${CMAKE_CURRENT_SOURCE_DIR}/blender/triangle.glb")
    set_tests_properties(blender-ray-smoke PROPERTIES TIMEOUT 30 ENVIRONMENT "SDL_VIDEODRIVER=dummy")
elseif(FREEJ_WITH_BLENDER)
    include(blender/BackendTests.cmake)
    add_executable(blender-layer-pixels blender/layer-pixels.cpp)
    target_include_directories(blender-layer-pixels PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(blender-layer-pixels PRIVATE libfreej freej_blender_backend)
    add_test(NAME blender-layer-pixels COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/blender/layer-pixels.py"
        "$<TARGET_FILE:blender-layer-pixels>" "${CMAKE_CURRENT_SOURCE_DIR}/blender")
    set_tests_properties(blender-layer-pixels PROPERTIES TIMEOUT 60
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;LIBGL_ALWAYS_SOFTWARE=1;MESA_SHADER_CACHE_DISABLE=true;EGL_PLATFORM=surfaceless;DISPLAY=;WAYLAND_DISPLAY=")
    if(NOT FREEJ_FREI0R_BUNDLED AND EXISTS "${FREEJ_FREI0R_BUNDLE}/modules/invert0r.so")
        set_property(TEST blender-layer-pixels APPEND PROPERTY ENVIRONMENT
            "FREEJ_BLENDER_TEST_INVERT=${FREEJ_FREI0R_BUNDLE}/modules/invert0r.so")
    endif()
    add_executable(blender-layer-native blender/layer-native.cpp)
    target_include_directories(blender-layer-native PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(blender-layer-native PRIVATE libfreej)
    add_test(NAME blender-layer-native COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/blender/layer-pixels.py"
        "$<TARGET_FILE:blender-layer-native>" "${CMAKE_CURRENT_SOURCE_DIR}/blender")
    set_tests_properties(blender-layer-native PROPERTIES TIMEOUT 90
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;LIBGL_ALWAYS_SOFTWARE=1;MESA_SHADER_CACHE_DISABLE=true;EGL_PLATFORM=surfaceless;DISPLAY=;WAYLAND_DISPLAY=")
    add_test(NAME blender-layer-native-no-context COMMAND blender-layer-native --expect-no-context
        "${CMAKE_CURRENT_SOURCE_DIR}/blender/fixtures/static.glb")
    set_tests_properties(blender-layer-native-no-context PROPERTIES TIMEOUT 30
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;LIBGL_ALWAYS_SOFTWARE=1;MESA_SHADER_CACHE_DISABLE=true;EGL_PLATFORM=surfaceless;DISPLAY=;WAYLAND_DISPLAY=;__EGL_VENDOR_LIBRARY_FILENAMES=/freej-missing-egl-vendor.json")
endif()
add_test(NAME pdf-config COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/pdf/test-config.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(pdf-config PROPERTIES TIMEOUT 60)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    if(FREEJ_WITH_PDF)
        set(pdf_installed_expect on)
    else()
        set(pdf_installed_expect off)
    endif()
    add_test(NAME pdf-installed-show COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/pdf/installed-show.py"
        --build "${PROJECT_BINARY_DIR}" --expect "${pdf_installed_expect}" --allow-unavailable-isolation)
    set_tests_properties(pdf-installed-show PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
    add_test(NAME pdf-isolation-contract COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/pdf/test-isolation-probe.py")
    set_tests_properties(pdf-isolation-contract PROPERTIES TIMEOUT 10)
endif()
if(FREEJ_WITH_PDF)
    add_executable(pdf-capability pdf/capability.cpp)
    target_include_directories(pdf-capability PRIVATE "${PROJECT_BINARY_DIR}")
    target_link_libraries(pdf-capability PRIVATE freej_pdf_backend ${FREEJ_PDF_TEST_LIBRARIES})
    add_test(NAME pdf-capability COMMAND pdf-capability)
    set_tests_properties(pdf-capability PROPERTIES TIMEOUT 15)
    add_executable(pdf-renderer-link pdf/renderer-link.cpp)
    target_link_libraries(pdf-renderer-link PRIVATE freej_pdf_backend ${FREEJ_PDF_DEPENDENCY} ${FREEJ_PDF_TEST_LIBRARIES})
    add_test(NAME pdf-renderer-link COMMAND pdf-renderer-link
        "${CMAKE_CURRENT_SOURCE_DIR}/pdf/two-pages.pdf")
    set_tests_properties(pdf-renderer-link PROPERTIES TIMEOUT 15)
    add_executable(pdf-document-open pdf/document-open.cpp)
    target_link_libraries(pdf-document-open PRIVATE freej_pdf_backend ${FREEJ_PDF_DEPENDENCY} ${FREEJ_PDF_TEST_LIBRARIES})
    add_test(NAME pdf-document-open COMMAND pdf-document-open "${CMAKE_CURRENT_SOURCE_DIR}/pdf")
    set_tests_properties(pdf-document-open PROPERTIES TIMEOUT 15)
    add_executable(pdf-slide-raster pdf/slide-raster.cpp)
    target_link_libraries(pdf-slide-raster PRIVATE freej_pdf_backend ${FREEJ_PDF_DEPENDENCY} ${FREEJ_PDF_TEST_LIBRARIES})
    add_test(NAME pdf-slide-raster COMMAND pdf-slide-raster "${CMAKE_CURRENT_SOURCE_DIR}/pdf")
    set_tests_properties(pdf-slide-raster PROPERTIES TIMEOUT 15)
    add_executable(pdf-slide-content pdf/slide-content.cpp)
    target_link_libraries(pdf-slide-content PRIVATE freej_pdf_backend ${FREEJ_PDF_DEPENDENCY} ${FREEJ_PDF_TEST_LIBRARIES})
    add_test(NAME pdf-slide-content COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/pdf/isolated-content.py" "$<TARGET_FILE:pdf-slide-content>"
        "${CMAKE_CURRENT_SOURCE_DIR}/pdf/content-slides.pdf")
    set_tests_properties(pdf-slide-content PROPERTIES TIMEOUT 15)
    add_executable(pdf-frame-cache pdf/frame-cache.cpp)
    target_link_libraries(pdf-frame-cache PRIVATE freej_pdf_backend ${FREEJ_PDF_DEPENDENCY} ${FREEJ_PDF_TEST_LIBRARIES})
    add_test(NAME pdf-frame-cache COMMAND pdf-frame-cache "${CMAKE_CURRENT_SOURCE_DIR}/pdf")
    set_tests_properties(pdf-frame-cache PROPERTIES TIMEOUT 30)
    add_executable(pdf-page-worker pdf/page-worker.cpp)
    target_link_libraries(pdf-page-worker PRIVATE freej_pdf_backend ${FREEJ_PDF_DEPENDENCY} ${FREEJ_PDF_TEST_LIBRARIES} Threads::Threads)
    add_test(NAME pdf-page-worker COMMAND pdf-page-worker "${CMAKE_CURRENT_SOURCE_DIR}/pdf")
    set_tests_properties(pdf-page-worker PROPERTIES TIMEOUT 45)
endif()
add_executable(btrack-contract audio/btrack-contract.cpp)
target_link_libraries(btrack-contract PRIVATE freej_btrack)
add_test(NAME btrack-contract COMMAND btrack-contract)
set_tests_properties(btrack-contract PROPERTIES TIMEOUT 20)

add_executable(beat-processor-test audio/beat-processor-test.cpp
    ../src/beat_processor.cpp ../src/audio_fft.cpp)
target_include_directories(beat-processor-test PRIVATE "${PROJECT_SOURCE_DIR}/src/include")
target_link_libraries(beat-processor-test PRIVATE freej_btrack PkgConfig::SAMPLERATE Threads::Threads)
add_test(NAME beat-processor-test COMMAND beat-processor-test)
set_tests_properties(beat-processor-test PROPERTIES TIMEOUT 60)

add_executable(native-profile-factory native-profile-factory.cpp)
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(native-profile-factory)
else()
    target_link_libraries(native-profile-factory PRIVATE libfreej)
endif()
add_test(NAME native-profile-factory COMMAND native-profile-factory
    "${CMAKE_CURRENT_SOURCE_DIR}/svg/renderer-contract.svg"
    "${CMAKE_CURRENT_SOURCE_DIR}/svg/malformed.svg")
set_tests_properties(native-profile-factory PROPERTIES TIMEOUT 15
    ENVIRONMENT "SDL_VIDEODRIVER=dummy")

if(FREEJ_WITH_LUNASVG)
    add_executable(svg-renderer-link svg/renderer-link.cpp)
    target_link_libraries(svg-renderer-link PRIVATE lunasvg::lunasvg plutovg::plutovg)
    add_test(NAME svg-renderer-link COMMAND svg-renderer-link)
    add_executable(svg-upstream-contract svg/upstream-contract.cpp)
    target_link_libraries(svg-upstream-contract PRIVATE lunasvg::lunasvg)
    add_test(NAME svg-upstream-contract COMMAND svg-upstream-contract
        "${CMAKE_CURRENT_SOURCE_DIR}/svg" "${CMAKE_CURRENT_SOURCE_DIR}/editor/fonts/DejaVuSans.ttf")
    add_executable(svg-document-parts svg/document-parts.cpp)
    target_link_libraries(svg-document-parts PRIVATE freej_svg_document)
    add_test(NAME svg-document-parts COMMAND svg-document-parts "${CMAKE_CURRENT_SOURCE_DIR}/svg")
    add_executable(svg-document-render svg/document-render.cpp)
    target_link_libraries(svg-document-render PRIVATE freej_svg_document lunasvg::lunasvg)
    add_test(NAME svg-document-render COMMAND svg-document-render
        "${CMAKE_CURRENT_SOURCE_DIR}/svg" "${CMAKE_CURRENT_SOURCE_DIR}/editor/fonts/DejaVuSans.ttf")
endif()
add_test(NAME mozjs-inputs COMMAND bash "${CMAKE_CURRENT_SOURCE_DIR}/test-mozjs-inputs.sh")
add_test(NAME musl-inputs COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/test-musl-inputs.py")
add_test(NAME edit-layout COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_layout.py" "$<TARGET_FILE:freej>")
set(path_reveal_example "${PROJECT_SOURCE_DIR}/.agents/skills/freej/examples/path-reveal.yaml")
add_test(NAME edit-path-reveal COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_path_reveal.py" "$<TARGET_FILE:freej>" "${path_reveal_example}")
set_tests_properties(edit-path-reveal PROPERTIES TIMEOUT 60)
set_tests_properties(edit-layout PROPERTIES TIMEOUT 60)
add_test(NAME edit-design COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_design.py" "$<TARGET_FILE:freej>")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_program(FREEJ_TEST_XVFB Xvfb)
    find_library(FREEJ_TEST_XTST NAMES Xtst libXtst.so.6)
    if(FREEJ_TEST_XVFB AND FREEJ_TEST_XTST)
        if(FREEJ_GPU_VULKAN_RESOLVED)
            get_target_property(review_sources freej SOURCES)
            set(review_absolute_sources)
            foreach(review_source IN LISTS review_sources)
                if(IS_ABSOLUTE "${review_source}" OR review_source MATCHES "^\\$<")
                    list(APPEND review_absolute_sources "${review_source}")
                else()
                    list(APPEND review_absolute_sources "${PROJECT_SOURCE_DIR}/src/${review_source}")
                endif()
            endforeach()
            add_executable(gpu-review-transport-driver ${review_absolute_sources} editor/startup-barrier.cpp)
            get_target_property(review_links freej LINK_LIBRARIES)
            get_target_property(review_includes freej INCLUDE_DIRECTORIES)
            get_target_property(review_definitions freej COMPILE_DEFINITIONS)
            target_link_libraries(gpu-review-transport-driver PRIVATE ${review_links})
            target_include_directories(gpu-review-transport-driver PRIVATE ${review_includes})
            target_compile_definitions(gpu-review-transport-driver PRIVATE ${review_definitions} FREEJ_TEST_WRAP FREEJ_TEST_REVIEW_GPU)
            foreach(review_wrap IN ITEMS avformat_find_stream_info avcodec_receive_frame av_sha_update SDL_CreateWindow
                    SDL_InitSubSystem SDL_QuitSubSystem SDL_DestroyAudioStream SDL_OpenAudioDeviceStream SDL_UpdateTexture
                    SDL_RenderPresent SDL_GetAudioStreamQueued SDL_SetWindowTitle SDL_ClaimWindowForGPUDevice SDL_AcquireGPUCommandBuffer
                    SDL_AcquireGPUSwapchainTexture SDL_SubmitGPUCommandBufferAndAcquireFence SDL_QueryGPUFence SDL_WaitForGPUFences)
                target_link_options(gpu-review-transport-driver PRIVATE "-Wl,--wrap=${review_wrap}")
            endforeach()
            if(FREEJ_HAVE_LIBRESSL)
                target_link_options(gpu-review-transport-driver PRIVATE -Wl,--wrap=SHA256_Update)
            endif()
            add_test(NAME gpu-review-transport COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/editor_transport.py"
                "$<TARGET_FILE:freej>" "$<TARGET_FILE:gpu-review-transport-driver>" "$<TARGET_FILE:editor-startup-barrier>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-review-transport")
            set_tests_properties(gpu-review-transport PROPERTIES TIMEOUT 240 SKIP_RETURN_CODE 77)
            add_test(NAME gpu-review-window COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/editor_review.py"
                "$<TARGET_FILE:freej>" "${CMAKE_CURRENT_BINARY_DIR}/gpu-review-window")
            set_tests_properties(gpu-review-window PROPERTIES TIMEOUT 240 SKIP_RETURN_CODE 77)
        endif()
        add_test(NAME edit-play-path-reveal COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_path_reveal.py" "$<TARGET_FILE:freej>" "${path_reveal_example}" --play)
        set_tests_properties(edit-play-path-reveal PROPERTIES TIMEOUT 60)
        add_test(NAME edit-play-beat-drivers COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_beat_drivers.py" "$<TARGET_FILE:freej>" --play)
        set_tests_properties(edit-play-beat-drivers PROPERTIES TIMEOUT 90)
        add_test(NAME edit-play COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play.py" "$<TARGET_FILE:freej>")
        add_test(NAME edit-play-portrait COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play.py" "$<TARGET_FILE:freej>" --portrait)
        add_test(NAME edit-play-layouts COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play.py" "$<TARGET_FILE:freej>" --layouts)
        add_test(NAME edit-play-notes COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play.py" "$<TARGET_FILE:freej>" --notes)
        add_test(NAME edit-play-note-return COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play.py" "$<TARGET_FILE:freej>" --note-return)
        add_test(NAME edit-play-approval COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play_approval.py" "$<TARGET_FILE:freej>")
        add_test(NAME edit-keynote-handoff COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_keynote_handoff.py" "$<TARGET_FILE:freej>")
        add_test(NAME edit-play-long COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play_long.py" "$<TARGET_FILE:freej>")
        add_test(NAME edit-play-startup COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play_startup.py" "$<TARGET_FILE:freej>")
        set_tests_properties(edit-play-startup PROPERTIES TIMEOUT 90)
        add_test(NAME edit-preview-matrix COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_preview_matrix.py" "$<TARGET_FILE:freej>")
        set_tests_properties(edit-preview-matrix PROPERTIES TIMEOUT 240)
        if(FREEJ_STRICT_STATIC)
            add_executable(editor-startup-driver editor/startup-driver.cpp editor/startup-barrier.cpp)
            target_include_directories(editor-startup-driver PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_BINARY_DIR}")
            target_compile_definitions(editor-startup-driver PRIVATE FREEJ_TEST_WRAP)
            target_link_options(editor-startup-driver PRIVATE -Wl,--wrap=avformat_find_stream_info,--wrap=avcodec_receive_frame,--wrap=av_sha_update,--wrap=SDL_CreateWindow,--wrap=SDL_InitSubSystem,--wrap=SDL_QuitSubSystem,--wrap=SDL_DestroyAudioStream,--wrap=SDL_OpenAudioDeviceStream,--wrap=SDL_UpdateTexture,--wrap=SDL_RenderPresent)
            target_link_options(editor-startup-driver PRIVATE -Wl,--wrap=SDL_GetAudioStreamQueued,--wrap=SDL_SetWindowTitle)
            if(FREEJ_HAVE_LIBRESSL)
                target_link_options(editor-startup-driver PRIVATE -Wl,--wrap=SHA256_Update)
            endif()
            freej_link_static_profile(editor-startup-driver)
            set(startup_barrier "$<TARGET_FILE:editor-startup-driver>" inprocess)
        else()
            add_library(editor-startup-barrier MODULE editor/startup-barrier.cpp)
            target_include_directories(editor-startup-barrier PRIVATE "${PROJECT_SOURCE_DIR}/src" "${PROJECT_BINARY_DIR}")
            # The preload hooks resolve the application's SDL/FFmpeg at runtime.
            # Linking SDL archives here pulls in a second copy of their exports.
            target_include_directories(editor-startup-barrier SYSTEM PRIVATE
                "$<TARGET_PROPERTY:freej_dependencies,INTERFACE_INCLUDE_DIRECTORIES>")
            target_compile_options(editor-startup-barrier PRIVATE
                "$<TARGET_PROPERTY:freej_dependencies,INTERFACE_COMPILE_OPTIONS>")
            target_compile_definitions(editor-startup-barrier PRIVATE
                "$<TARGET_PROPERTY:freej_dependencies,INTERFACE_COMPILE_DEFINITIONS>")
            target_link_libraries(editor-startup-barrier PRIVATE ${CMAKE_DL_LIBS})
            set(startup_barrier "$<TARGET_FILE:editor-startup-barrier>" preload)
        endif()
        add_test(NAME edit-play-progress COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play_progress.py"
            "$<TARGET_FILE:freej>" ${startup_barrier})
        set_tests_properties(edit-play-progress PROPERTIES TIMEOUT 90)
        add_test(NAME edit-play-audio-output COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_audio_output.py"
            "$<TARGET_FILE:freej>" ${startup_barrier})
        set_tests_properties(edit-play-audio-output PROPERTIES TIMEOUT 90)
        add_test(NAME edit-play-audio-transport COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_audio_transport.py"
            "$<TARGET_FILE:freej>" ${startup_barrier})
        set_tests_properties(edit-play-audio-transport PROPERTIES TIMEOUT 180)
        add_executable(editor-progress-driver editor/progress-driver.cpp)
        target_include_directories(editor-progress-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
        target_link_libraries(editor-progress-driver PRIVATE freej_dependencies)
        if(FREEJ_STRICT_STATIC)
            freej_link_static_profile(editor-progress-driver)
        endif()
        add_test(NAME edit-play-progress-rendering COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_progress_rendering.py"
            "$<TARGET_FILE:freej>" "$<TARGET_FILE:editor-progress-driver>" ${startup_barrier})
        set_tests_properties(edit-play-progress-rendering PROPERTIES TIMEOUT 90)
        add_test(NAME edit-preparation-deadline COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_preparation_deadline.py"
            "$<TARGET_FILE:freej>" ${startup_barrier})
        set_tests_properties(edit-preparation-deadline PROPERTIES TIMEOUT 45)
        add_test(NAME edit-play-startup-continuity COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_play_startup_continuity.py"
            "$<TARGET_FILE:freej>" ${startup_barrier})
        set_tests_properties(edit-play-startup-continuity PROPERTIES TIMEOUT 60)
        add_test(NAME edit-preview-background-index COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_preview_background_index.py"
            "$<TARGET_FILE:freej>" ${startup_barrier} "$<TARGET_FILE:editor-video-index-load-driver>")
        set_tests_properties(edit-preview-background-index PROPERTIES TIMEOUT 90)
        add_test(NAME edit-preparation-dummy-screen COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_preparation_dummy_screen.py"
            "$<TARGET_FILE:freej>" ${startup_barrier})
        set_tests_properties(edit-preparation-dummy-screen PROPERTIES TIMEOUT 100)
        add_test(NAME edit-composite-fade COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_composite_fade.py" "$<TARGET_FILE:freej>")
        set_tests_properties(edit-composite-fade PROPERTIES TIMEOUT 150)
        set_tests_properties(edit-play-long PROPERTIES TIMEOUT 120)
        set_tests_properties(edit-play PROPERTIES TIMEOUT 180)
        set_tests_properties(edit-play-portrait PROPERTIES TIMEOUT 90)
        set_tests_properties(edit-play-layouts PROPERTIES TIMEOUT 90)
        set_tests_properties(edit-play-notes PROPERTIES TIMEOUT 90)
        set_tests_properties(edit-play-note-return PROPERTIES TIMEOUT 90)
        set_tests_properties(edit-play-approval PROPERTIES TIMEOUT 90)
        set_tests_properties(edit-keynote-handoff PROPERTIES TIMEOUT 120)
    endif()
endif()
add_test(NAME edit-skill COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_skill.py"
    "$<TARGET_FILE:freej>" "$<TARGET_FILE:freej-script-test>")
set_tests_properties(edit-skill PROPERTIES TIMEOUT 180)
add_test(NAME edit-effects COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_effects.py"
    "${PROJECT_BINARY_DIR}" "${FREEJ_NATIVE_PROFILE}" "${CMAKE_C_COMPILER}")
set_tests_properties(edit-effects PROPERTIES TIMEOUT 180)
if(FREEJ_FREI0R_BUNDLED)
    add_test(NAME edit-picture-operations COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_picture_operations.py"
        "$<TARGET_FILE:freej>" "${PROJECT_BINARY_DIR}/tests/edit-picture-operations-evidence")
    set_tests_properties(edit-picture-operations PROPERTIES TIMEOUT 180)
endif()
add_test(NAME edit-inventory COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_inventory.py"
    "$<TARGET_FILE:freej>" "${FREEJ_FREI0R_BUNDLE}")
set_tests_properties(edit-inventory PROPERTIES TIMEOUT 60)
add_test(NAME edit-inventory-guide COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_inventory_guide.py"
    "${PROJECT_BINARY_DIR}" "${FREEJ_FREI0R_BUNDLE}")
set_tests_properties(edit-inventory-guide PROPERTIES TIMEOUT 180)
if(FREEJ_FREI0R_BUNDLED AND NOT EXISTS "${FREEJ_FREI0R_BUNDLE}/plugins.json")
    add_executable(editor-inventory-unknown editor/inventory-unknown.cpp)
    target_include_directories(editor-inventory-unknown PRIVATE "${PROJECT_SOURCE_DIR}/src")
    if(FREEJ_STRICT_STATIC)
        target_link_options(editor-inventory-unknown PRIVATE -Wl,--wrap=f0r_bundle_plugin_count,--wrap=f0r_bundle_plugin_by_index,--wrap=f0r_bundle_plugin_by_id)
        freej_link_static_profile(editor-inventory-unknown)
    else()
        target_compile_definitions(editor-inventory-unknown PRIVATE FREEJ_TEST_SHARED_BUNDLE)
        set_target_properties(editor-inventory-unknown PROPERTIES ENABLE_EXPORTS TRUE)
        target_link_libraries(editor-inventory-unknown PRIVATE libfreej)
    endif()
    add_test(NAME edit-inventory-unknown COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_inventory_unknown.py"
        "${PROJECT_BINARY_DIR}" "$<TARGET_FILE:editor-inventory-unknown>")
    set_tests_properties(edit-inventory-unknown PROPERTIES TIMEOUT 180)
endif()
add_executable(editor-text-oracle editor/text-oracle.cpp)
target_link_libraries(editor-text-oracle PRIVATE freej_dependencies)
if(FREEJ_STRICT_STATIC)
    target_link_options(editor-text-oracle PRIVATE -static -pthread)
    target_link_libraries(editor-text-oracle PRIVATE "$<LINK_GROUP:RESCAN,${FREEJ_STATIC_ARCHIVES},m,dl,rt>")
endif()
if(FREEJ_STRICT_STATIC)
    add_executable(editor-font-snapshot-driver editor/publication-driver.cpp editor/font-replacement.c)
    target_include_directories(editor-font-snapshot-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_compile_definitions(editor-font-snapshot-driver PRIVATE FREEJ_TEST_WRAP)
    target_link_options(editor-font-snapshot-driver PRIVATE -Wl,--wrap=TTF_OpenFont,--wrap=TTF_OpenFontIO)
    freej_link_static_profile(editor-font-snapshot-driver)
    set(font_snapshot_test "$<TARGET_FILE:editor-font-snapshot-driver>" inprocess)
else()
    add_library(editor-font-replacement MODULE editor/font-replacement.c)
    target_link_libraries(editor-font-replacement PRIVATE freej_dependencies ${CMAKE_DL_LIBS})
    set(font_snapshot_test "$<TARGET_FILE:editor-font-replacement>" preload)
endif()
set(editor_text_profile legacy)
set(editor_resolve_profile legacy)
set(editor_delivery_profile "${FREEJ_NATIVE_PROFILE}")
if(FREEJ_STRICT_STATIC AND FREEJ_MOZJS_STAGE)
    set(editor_text_profile musl)
    set(editor_resolve_profile musl)
    set(editor_delivery_profile musl)
elseif(FREEJ_USE_SYSTEM_FFMPEG)
    set(editor_resolve_profile system)
endif()
if(NOT FREEJ_STRICT_STATIC AND FREETYPE_VERSION_STRING VERSION_EQUAL "2.13.2")
    set(editor_text_profile freetype-2.13.2)
endif()
add_test(NAME edit-text COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_text.py"
    "${PROJECT_BINARY_DIR}" "$<TARGET_FILE:editor-text-oracle>" ${font_snapshot_test} "${editor_text_profile}")
set_tests_properties(edit-text PROPERTIES TIMEOUT 240)
add_test(NAME edit-audition COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_audition.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(edit-audition PROPERTIES TIMEOUT 120)
add_test(NAME edit-tracks COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_tracks.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(edit-tracks PROPERTIES TIMEOUT 120)

add_test(NAME edit-probe COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_probe.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(edit-probe PROPERTIES TIMEOUT 90)
add_executable(editor-video-index-driver editor/video-index-driver.cpp)
target_include_directories(editor-video-index-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-video-index-driver)
else()
    target_link_libraries(editor-video-index-driver PRIVATE libfreej)
endif()
add_test(NAME edit-video-index-format COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_video_index.py" "${PROJECT_BINARY_DIR}"
    "$<TARGET_FILE:editor-video-index-driver>")
set_tests_properties(edit-video-index-format PROPERTIES TIMEOUT 120)
add_executable(editor-video-index-load-driver editor/video-index-load-driver.cpp)
target_include_directories(editor-video-index-load-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    target_sources(editor-video-index-load-driver PRIVATE editor/video-index-barrier.cpp)
    target_compile_definitions(editor-video-index-load-driver PRIVATE FREEJ_TEST_WRAP)
    target_link_options(editor-video-index-load-driver PRIVATE -Wl,--wrap=fsync,--wrap=rename,--wrap=avcodec_receive_frame)
    freej_link_static_profile(editor-video-index-load-driver)
    set(video_index_barrier "$<TARGET_FILE:editor-video-index-load-driver>" inprocess)
else()
    target_link_libraries(editor-video-index-load-driver PRIVATE libfreej)
    add_library(editor-video-index-barrier MODULE editor/video-index-barrier.cpp)
    target_include_directories(editor-video-index-barrier PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_link_libraries(editor-video-index-barrier PRIVATE freej_dependencies ${CMAKE_DL_LIBS})
    set(video_index_barrier "$<TARGET_FILE:editor-video-index-barrier>" preload)
endif()
add_test(NAME edit-video-index-publication COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_video_index_publication.py" "${PROJECT_BINARY_DIR}"
    "$<TARGET_FILE:editor-video-index-load-driver>" ${video_index_barrier} "$<TARGET_FILE:freej>")
set_tests_properties(edit-video-index-publication PROPERTIES TIMEOUT 120)
add_test(NAME edit-video-index-reload COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_video_index_reload.py" "${PROJECT_BINARY_DIR}"
    "$<TARGET_FILE:editor-video-index-load-driver>" "$<TARGET_FILE:freej>")
set_tests_properties(edit-video-index-reload PROPERTIES TIMEOUT 120)
add_test(NAME edit-resolve COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_resolve.py" "${PROJECT_BINARY_DIR}"
    "$<TARGET_FILE:editor-resolve-driver>" "${editor_resolve_profile}")
set_tests_properties(edit-resolve PROPERTIES TIMEOUT 120)
if(FREEJ_STRICT_STATIC)
    add_executable(editor-publication-driver editor/publication-driver.cpp editor/publication-barrier.c)
    target_include_directories(editor-publication-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    target_compile_definitions(editor-publication-driver PRIVATE FREEJ_TEST_WRAP)
    target_link_options(editor-publication-driver PRIVATE -Wl,--wrap=fsync,--wrap=close)
    freej_link_static_profile(editor-publication-driver)
    set(publication_test "$<TARGET_FILE:editor-publication-driver>" inprocess)
else()
    add_library(editor-publication-barrier MODULE editor/publication-barrier.c)
    target_link_libraries(editor-publication-barrier PRIVATE ${CMAKE_DL_LIBS})
    set(publication_test "$<TARGET_FILE:editor-publication-barrier>" preload)
endif()
add_test(NAME edit-media-free-sequence COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_media_free_sequence.py" "$<TARGET_FILE:freej>")
set_tests_properties(edit-media-free-sequence PROPERTIES TIMEOUT 60)
if(FREEJ_WITH_CAIRO)
    add_test(NAME edit-media-free-vector COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_media_free_sequence.py"
        "$<TARGET_FILE:freej>" "$<TARGET_FILE:freej-script-test>" vector)
    set_tests_properties(edit-media-free-vector PROPERTIES TIMEOUT 60)
endif()
if(FREEJ_FREI0R_BUNDLED)
    add_test(NAME edit-media-free-generator COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_media_free_sequence.py"
        "$<TARGET_FILE:freej>" "$<TARGET_FILE:freej-script-test>" frei0r)
    set_tests_properties(edit-media-free-generator PROPERTIES TIMEOUT 60)
endif()
add_executable(editor-show-rehearsal-driver editor/show-rehearsal-driver.cpp)
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-show-rehearsal-driver)
else()
    target_link_libraries(editor-show-rehearsal-driver PRIVATE libfreej)
endif()
add_test(NAME edit-show-delivery COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_show_delivery.py"
    "$<TARGET_FILE:freej>" "$<TARGET_FILE:editor-show-rehearsal-driver>")
set_tests_properties(edit-show-delivery PROPERTIES TIMEOUT 240 SKIP_RETURN_CODE 77)

add_executable(h264-selection-driver editor/h264-selection.cpp)
target_include_directories(h264-selection-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(h264-selection-driver)
else()
    target_link_libraries(h264-selection-driver PRIVATE libfreej)
endif()
add_test(NAME edit-h264-selection COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_h264_selection.py"
    "$<TARGET_FILE:h264-selection-driver>" "$<TARGET_FILE:freej>")
set_tests_properties(edit-h264-selection PROPERTIES TIMEOUT 40)

add_executable(h264-frame-driver editor/h264-frames.cpp)
target_include_directories(h264-frame-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(h264-frame-driver)
else()
    target_link_libraries(h264-frame-driver PRIVATE libfreej)
endif()
add_test(NAME edit-h264-frames COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_h264_frames.py"
    "$<TARGET_FILE:h264-frame-driver>" "$<TARGET_FILE:freej>")
set_tests_properties(edit-h264-frames PROPERTIES TIMEOUT 90)

add_test(NAME edit-live-interrupt COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_live_interrupt.py" "$<TARGET_FILE:freej>")
set_tests_properties(edit-live-interrupt PROPERTIES TIMEOUT 40)
add_executable(editor-show-ticks-driver editor/show-ticks.cpp)
target_include_directories(editor-show-ticks-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-show-ticks-driver)
else()
    target_link_libraries(editor-show-ticks-driver PRIVATE libfreej)
endif()
add_test(NAME edit-show-ticks COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_show_ticks.py" "$<TARGET_FILE:editor-show-ticks-driver>")
set_tests_properties(edit-show-ticks PROPERTIES TIMEOUT 40)
add_test(NAME edit-show-render-interrupt COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_show_ticks.py" "$<TARGET_FILE:freej>" --render-cli)
set_tests_properties(edit-show-render-interrupt PROPERTIES TIMEOUT 30)
add_test(NAME edit-reference-export COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_reference_export.py" "${PROJECT_BINARY_DIR}"
    ${publication_test} "$<TARGET_FILE:editor-cue-driver>" "$<TARGET_FILE:freej-script-test>")
set_tests_properties(edit-reference-export PROPERTIES TIMEOUT 120)
if(FREEJ_WITH_CAIRO)
    add_test(NAME edit-vector-cues COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_vector_cues.py" "$<TARGET_FILE:freej>"
        "$<TARGET_FILE:freej-script-test>" "$<TARGET_FILE:editor-cue-driver>"
        "${PROJECT_SOURCE_DIR}/.agents/skills/freej/scripts/vector-overlay.js")
    set_tests_properties(edit-vector-cues PROPERTIES TIMEOUT 90)
    add_test(NAME edit-vector-motion COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_vector_motion.py" "$<TARGET_FILE:freej-script-test>"
        "${PROJECT_SOURCE_DIR}/scripts/javascript/lib/vector-motion.js")
    set_tests_properties(edit-vector-motion PROPERTIES TIMEOUT 40)
    add_test(NAME edit-rgba-frame COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_rgba_frame.py" "$<TARGET_FILE:freej>"
        "$<TARGET_FILE:freej-script-test>" "${PROJECT_SOURCE_DIR}/scripts/javascript/lib/vector-glow.js")
    set_tests_properties(edit-rgba-frame PROPERTIES TIMEOUT 60)
    add_test(NAME edit-vector-effect-groups COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_vector_effect_groups.py"
        "$<TARGET_FILE:freej-script-test>" "$<IF:$<BOOL:${FREEJ_FREI0R_BUNDLED}>,ON,OFF>")
    set_tests_properties(edit-vector-effect-groups PROPERTIES TIMEOUT 40)
endif()
if(FREEJ_WITH_TEXT)
    add_test(NAME edit-text-caption COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_text_caption.py"
        "$<TARGET_FILE:freej-script-test>" "${CMAKE_CURRENT_SOURCE_DIR}/editor/fonts/DejaVuSans.ttf"
        "$<IF:$<BOOL:${FREEJ_FREI0R_BUNDLED}>,ON,OFF>")
    set_tests_properties(edit-text-caption PROPERTIES TIMEOUT 40)
endif()
add_executable(editor-resolve-driver editor/resolve-driver.cpp)
add_executable(editor-review-driver editor/review-driver.cpp)
add_executable(editor-delivery-snapshot-driver editor/delivery-snapshot-driver.cpp)
target_include_directories(editor-delivery-snapshot-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-delivery-snapshot-driver)
else()
    target_link_libraries(editor-delivery-snapshot-driver PRIVATE libfreej)
endif()
add_executable(editor-cue-driver editor/cue-driver.cpp)
target_include_directories(editor-cue-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-cue-driver)
else()
    target_link_libraries(editor-cue-driver PRIVATE libfreej)
endif()
target_include_directories(editor-review-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-review-driver)
else()
    target_link_libraries(editor-review-driver PRIVATE libfreej)
endif()
add_test(NAME edit-review-identity COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_review_identity.py" "$<TARGET_FILE:editor-review-driver>")
set_tests_properties(edit-review-identity PROPERTIES TIMEOUT 120)
add_executable(editor-barrier-driver editor/barrier-test.cpp)
target_include_directories(editor-barrier-driver PRIVATE "${PROJECT_SOURCE_DIR}/src/engine")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-barrier-driver)
else()
    target_link_libraries(editor-barrier-driver PRIVATE libfreej)
endif()
add_test(NAME edit-barrier COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_barrier.py"
    "${PROJECT_BINARY_DIR}" "$<TARGET_FILE:editor-barrier-driver>")
set_tests_properties(edit-barrier PROPERTIES TIMEOUT 40)
add_executable(editor-preparation-progress-driver editor/preparation-progress-driver.cpp)
target_include_directories(editor-preparation-progress-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-preparation-progress-driver)
else()
    target_link_libraries(editor-preparation-progress-driver PRIVATE libfreej)
endif()
add_test(NAME edit-preparation-progress COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_preparation_progress.py" "$<TARGET_FILE:editor-preparation-progress-driver>")
set_tests_properties(edit-preparation-progress PROPERTIES TIMEOUT 40)
add_executable(editor-scheduler-driver editor/scheduler-test.cpp)
target_include_directories(editor-scheduler-driver PRIVATE "${PROJECT_SOURCE_DIR}/src/engine")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-scheduler-driver)
else()
    target_link_libraries(editor-scheduler-driver PRIVATE libfreej)
endif()
add_test(NAME edit-scheduler-mode COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_scheduler_mode.py"
    "${PROJECT_BINARY_DIR}" "$<TARGET_FILE:editor-scheduler-driver>")
set_tests_properties(edit-scheduler-mode PROPERTIES TIMEOUT 120 ENVIRONMENT "SDL_VIDEODRIVER=dummy")
target_include_directories(editor-resolve-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-resolve-driver)
else()
    target_link_libraries(editor-resolve-driver PRIVATE libfreej)
endif()

function(freej_engine_test target source)
    add_executable(${target} "${source}")
    target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/src/engine"
        "${PROJECT_SOURCE_DIR}/lib/sdl_gfx")
    if(FREEJ_STRICT_STATIC)
        freej_link_static_profile(${target})
    else()
        target_link_libraries(${target} PRIVATE libfreej)
    endif()
    add_test(NAME ${target} COMMAND ${target})
endfunction()

freej_engine_test(frame-step-test show-replay/frame-step-test.cpp)
add_executable(gpu-reference-driver gpu/reference.cpp)
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(gpu-reference-driver)
else()
    target_link_libraries(gpu-reference-driver PRIVATE freej_dependencies)
endif()
foreach(reference_case IN ITEMS replay mutation)
    add_test(NAME gpu-reference-${reference_case} COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/gpu/reference.py" "$<TARGET_FILE:gpu-reference-driver>"
        "${CMAKE_CURRENT_SOURCE_DIR}/gpu/reference.json"
        "${CMAKE_CURRENT_BINARY_DIR}/gpu-reference-${reference_case}" ${reference_case})
    set_tests_properties(gpu-reference-${reference_case} PROPERTIES TIMEOUT 20
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
endforeach()
add_executable(gpu-scenes-driver gpu/scenes.cpp)
target_include_directories(gpu-scenes-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(gpu-scenes-driver)
else()
    target_link_libraries(gpu-scenes-driver PRIVATE libfreej)
endif()
add_test(NAME gpu-cpu-reference COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/gpu/scenes.py" "$<TARGET_FILE:gpu-scenes-driver>"
    "${CMAKE_CURRENT_SOURCE_DIR}/gpu/scenes.json" "${CMAKE_CURRENT_BINARY_DIR}/gpu-cpu-reference"
    "$<TARGET_FILE:freej>" "${CMAKE_CURRENT_SOURCE_DIR}/gpu/clock.js")
set_tests_properties(gpu-cpu-reference PROPERTIES TIMEOUT 90
    ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
add_executable(gpu-replay-driver gpu/measure.cpp)
target_include_directories(gpu-replay-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(gpu-replay-driver)
else()
    target_link_libraries(gpu-replay-driver PRIVATE libfreej)
endif()
add_test(NAME gpu-replay-metrics COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/gpu/measure.py" "$<TARGET_FILE:gpu-replay-driver>"
    "${CMAKE_CURRENT_BINARY_DIR}/gpu-replay-metrics")
set_tests_properties(gpu-replay-metrics PROPERTIES TIMEOUT 30
    ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(mixer-reference-driver mixer/reference.cpp)
    target_include_directories(mixer-reference-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
    if(FREEJ_STRICT_STATIC)
        freej_link_static_profile(mixer-reference-driver)
    else()
        target_link_libraries(mixer-reference-driver PRIVATE libfreej)
    endif()
    add_test(NAME mixer-reference COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/mixer/reference.py" "$<TARGET_FILE:mixer-reference-driver>"
        "${CMAKE_CURRENT_BINARY_DIR}/mixer-reference-evidence")
    set_tests_properties(mixer-reference PROPERTIES TIMEOUT 30
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
endif()
freej_engine_test(edit-clock editor/clock-test.cpp)
freej_engine_test(frei0r-policy-test editor/frei0r-policy-test.cpp)
target_include_directories(frei0r-policy-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
set_tests_properties(edit-clock PROPERTIES TIMEOUT 20 ENVIRONMENT "SDL_VIDEODRIVER=dummy")
freej_engine_test(lifetime-test show-replay/lifetime-test.cpp)
add_executable(gpu-snapshot-driver gpu/snapshot.cpp)
target_include_directories(gpu-snapshot-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(gpu-snapshot-driver)
else()
    target_sources(gpu-snapshot-driver PRIVATE "${PROJECT_SOURCE_DIR}/src/gpu/snapshot.cpp")
    target_link_libraries(gpu-snapshot-driver PRIVATE libfreej)
endif()
if(FREEJ_STRICT_STATIC AND CMAKE_GENERATOR MATCHES "Ninja")
    add_test(NAME strict-object-ownership COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/strict-object-ownership.py" "${PROJECT_BINARY_DIR}" "${CMAKE_LINKER}")
    set_tests_properties(strict-object-ownership PROPERTIES TIMEOUT 30)
endif()
foreach(snapshot_case generation-reuse detach-reattach deletion-before-submit params-only buffer-mismatch auto-features)
    add_test(NAME gpu-snapshot-${snapshot_case} COMMAND gpu-snapshot-driver ${snapshot_case})
    set_tests_properties(gpu-snapshot-${snapshot_case} PROPERTIES TIMEOUT 20
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
endforeach()
if(FREEJ_WITH_PDF)
    add_executable(pdf-layer-native pdf/layer-native.cpp)
    target_include_directories(pdf-layer-native PRIVATE "${PROJECT_SOURCE_DIR}/src/engine")
    target_link_libraries(pdf-layer-native PRIVATE libfreej)
    add_test(NAME pdf-layer-native COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/pdf/native-contract.py"
        "$<TARGET_FILE:pdf-layer-native>" "$<TARGET_FILE:libfreej>"
        "${PROJECT_SOURCE_DIR}/src/include")
    set_tests_properties(pdf-layer-native PROPERTIES TIMEOUT 30
        ENVIRONMENT "SDL_VIDEODRIVER=dummy")
    set_tests_properties(pdf-layer-native PROPERTIES
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/pdf")
endif()
if(FREEJ_WITH_LUNASVG)
    freej_engine_test(svg-show-replay show-replay/svg-show-replay.cpp)
    target_include_directories(svg-show-replay PRIVATE "${PROJECT_SOURCE_DIR}/src")
    set_tests_properties(svg-show-replay PROPERTIES TIMEOUT 20
        ENVIRONMENT "SDL_VIDEODRIVER=dummy")
endif()
freej_engine_test(movie-replay-test show-replay/movie-replay-test.cpp)
freej_engine_test(gpu-decode-live gpu/decode_live.cpp)
set_tests_properties(gpu-decode-live PROPERTIES
    ENVIRONMENT "MOVIE_TEST_CLIP=${CMAKE_CURRENT_SOURCE_DIR}/show-replay/movie-av.mov")
freej_engine_test(freej-script-test script.cpp)
target_sources(freej-script-test PRIVATE pdf/js-show.cpp)
target_sources(freej-script-test PRIVATE blender/js-show.cpp)
if(FREEJ_WITH_BLENDER)
    add_test(NAME blender-js-show COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/blender/layer-pixels.py"
        "$<TARGET_FILE:freej-script-test>" "${CMAKE_CURRENT_SOURCE_DIR}/blender" blender-js-show)
    set_tests_properties(blender-js-show PROPERTIES TIMEOUT 60
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;LIBGL_ALWAYS_SOFTWARE=1;MESA_SHADER_CACHE_DISABLE=true;EGL_PLATFORM=surfaceless;DISPLAY=;WAYLAND_DISPLAY=")
    if(NOT FREEJ_BLENDER_RAY)
        add_test(NAME blender-js-no-context COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/blender/layer-pixels.py"
            "$<TARGET_FILE:freej-script-test>" "${CMAKE_CURRENT_SOURCE_DIR}/blender" blender-js-show)
        set_tests_properties(blender-js-no-context PROPERTIES TIMEOUT 30
            ENVIRONMENT "FREEJ_BLENDER_JS_NO_CONTEXT=1;SDL_VIDEODRIVER=dummy;LIBGL_ALWAYS_SOFTWARE=1;EGL_PLATFORM=surfaceless;DISPLAY=;WAYLAND_DISPLAY=;__EGL_VENDOR_LIBRARY_FILENAMES=/freej-missing-egl-vendor.json")
    endif()
else()
    add_test(NAME blender-js-absent COMMAND freej-script-test blender-js-show . .)
endif()
if(FREEJ_WITH_PDF)
    add_test(NAME pdf-js-show COMMAND freej-script-test pdf-js-show)
    set_tests_properties(pdf-js-show PROPERTIES TIMEOUT 45
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/pdf"
        ENVIRONMENT "SDL_VIDEODRIVER=dummy")
else()
    add_test(NAME pdf-js-absent COMMAND freej-script-test pdf-js-show)
endif()
if(FREEJ_WITH_LUNASVG)
    add_test(NAME svg-js-lifetime COMMAND freej-script-test svg-js-lifetime)
    add_test(NAME svg-js-animation COMMAND freej-script-test svg-js-animation)
    set_tests_properties(svg-js-lifetime svg-js-animation PROPERTIES TIMEOUT 20
        WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/svg"
        ENVIRONMENT "SDL_VIDEODRIVER=dummy")
endif()
add_executable(picture-driver show-replay/picture-driver.cpp)
target_include_directories(picture-driver PRIVATE "${PROJECT_SOURCE_DIR}/src/include")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(picture-driver)
else()
    target_link_libraries(picture-driver PRIVATE libfreej)
endif()
add_test(NAME freej-script-picture COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test-picture.py" "$<TARGET_FILE:freej>"
    "${PROJECT_SOURCE_DIR}/scripts/javascript/lib/picture.js" --driver "$<TARGET_FILE:picture-driver>"
    --output "${PROJECT_BINARY_DIR}/tests/picture-evidence")
set_tests_properties(freej-script-picture PROPERTIES TIMEOUT 180 SKIP_RETURN_CODE 77)
add_test(NAME freej-script-native-picture COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test-native-picture.py" "$<TARGET_FILE:freej>"
    "${PROJECT_SOURCE_DIR}/scripts/javascript/lib/picture.js" "${PROJECT_BINARY_DIR}/tests/native-picture-evidence")
set_tests_properties(freej-script-native-picture PROPERTIES TIMEOUT 90)
add_test(NAME freej-script-recipes COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test-recipes.py" "$<TARGET_FILE:freej>"
    "${PROJECT_SOURCE_DIR}/scripts/javascript" --driver "$<TARGET_FILE:picture-driver>"
    --output "${PROJECT_BINARY_DIR}/tests/recipe-evidence")
set_tests_properties(freej-script-recipes PROPERTIES TIMEOUT 300 SKIP_RETURN_CODE 77)
add_test(NAME freej-script-scene COMMAND freej-script-test scene)
if(FREEJ_WITH_CAIRO)
    add_test(NAME freej-script-vector-path COMMAND freej-script-test vector-path)
    add_test(NAME freej-script-vector-atomic COMMAND freej-script-test vector-atomic)
    set_tests_properties(freej-script-vector-path freej-script-vector-atomic
        PROPERTIES TIMEOUT 20 ENVIRONMENT "SDL_VIDEODRIVER=dummy")
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        # Check the exception-free painter shared by the WASI replay and web
        # reactor with the configured compiler. This is not a WASI link test.
        list(TRANSFORM CAIRO_INCLUDE_DIRS PREPEND "-I" OUTPUT_VARIABLE painter_cairo_includes)
        add_test(NAME vector-painter-wasi-contract COMMAND "${CMAKE_CXX_COMPILER}"
            -std=c++20 -fno-exceptions -fsyntax-only -D__wasi__=1 -DXP_UNIX
            "-I${PROJECT_BINARY_DIR}" "-I${PROJECT_SOURCE_DIR}/src/include" ${painter_cairo_includes}
            "${PROJECT_SOURCE_DIR}/src/vector_painter.cpp")
        set_tests_properties(vector-painter-wasi-contract PROPERTIES TIMEOUT 30)
    endif()
    if(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND FREEJ_STRICT_STATIC)
        # Exercise the real Windows JS host with the native SDK/ABI. This does
        # not validate Win32, native Windows delivery or display performance.
        set(windows_drawing_sources windows/main.cpp windows/playback.cpp windows/artwork.cpp windows/presenter.cpp
            windows/timeline.cpp editor/timeline_show.cpp editor/json.cpp
            windows/drawing_js.cpp show_export.cpp preview_sheet.cpp vector_painter.cpp
            geo_path.cpp geo_path_js.cpp jsparser.cpp context_js.cpp show_script.cpp layer_js.cpp filter_js.cpp
            script_values.cpp show_contract.cpp image_analysis.cpp image_analysis_js.cpp static_loader.cpp)
        list(TRANSFORM windows_drawing_sources PREPEND "${PROJECT_SOURCE_DIR}/src/")
        # Match the standalone Windows-lite support graph. Keep the portable
        # registry on Linux; the driver supplies the unavailable DLL methods.
        set(windows_drawing_filter_sources plugger.cpp frei0r.cpp filter.cpp filter_instance.cpp
            parameter.cpp linklist.cpp logging.cpp engine/filter_chain.cpp)
        list(TRANSFORM windows_drawing_filter_sources PREPEND "${PROJECT_SOURCE_DIR}/src/")
        add_library(windows-drawing-filters OBJECT ${windows_drawing_filter_sources})
        target_include_directories(windows-drawing-filters PRIVATE "${PROJECT_BINARY_DIR}"
            "${PROJECT_SOURCE_DIR}/src/include")
        target_include_directories(windows-drawing-filters BEFORE PRIVATE "${FREEJ_FREI0R_INCLUDE}")
        target_link_libraries(windows-drawing-filters PRIVATE freej_dependencies freej_mozjs)
        add_executable(windows-drawing-driver windows/drawing-driver.cpp editor/show-ticks.cpp ${windows_drawing_sources})
        if(FREEJ_WITH_LUNASVG)
            target_sources(windows-drawing-driver PRIVATE "${PROJECT_SOURCE_DIR}/src/lunasvg_layer_js.cpp")
            target_link_libraries(windows-drawing-driver PRIVATE freej_svg_document)
        endif()
        target_include_directories(windows-drawing-driver PRIVATE "${PROJECT_SOURCE_DIR}/src"
            "${PROJECT_SOURCE_DIR}/src/media" "${PROJECT_SOURCE_DIR}/src/include"
            "${PROJECT_BINARY_DIR}")
        target_include_directories(windows-drawing-driver BEFORE PRIVATE "${FREEJ_FREI0R_INCLUDE}")
        target_compile_definitions(windows-drawing-driver PRIVATE HAVE_WINDOWS=1
            FREEJ_WINDOWS_SHOW_HOST FREEJ_PLAYBACK_TESTING)
        target_link_libraries(windows-drawing-driver PRIVATE windows-drawing-filters
            freej_movie_decoder freej_mixer freej_dependencies
            "$<LINK_GROUP:RESCAN,freej_mozjs,${FREEJ_MOZJS_SUPPORT},${FREEJ_STATIC_ARCHIVES},${freej_static_link_tail}>")
        target_link_options(windows-drawing-driver PRIVATE -static -pthread "LINKER:--wrap=dlopen"
            ${FREI0R_BUNDLE_STATIC_LDFLAGS_OTHER})
        if(NOT FREEJ_MOZJS_STAGE)
            target_link_options(windows-drawing-driver PRIVATE "LINKER:--wrap=dlmopen")
        endif()
        target_link_options(windows-drawing-driver PRIVATE "LINKER:--wrap=cairo_image_surface_create"
            "LINKER:--wrap=cairo_paint" "LINKER:--wrap=cairo_fill" "LINKER:--wrap=cairo_stroke"
            "LINKER:--wrap=cairo_paint_with_alpha" "LINKER:--wrap=cairo_pattern_create_linear"
            "LINKER:--wrap=cairo_pattern_create_radial"
            "LINKER:--wrap=_ZN10freej_show10ShowWriter5writeER11SDL_Surfacei")
        add_test(NAME windows-drawing-atomic COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/windows/drawing.py" "$<TARGET_FILE:windows-drawing-driver>"
            "${CMAKE_CURRENT_BINARY_DIR}/windows-drawing-atomic")
        set_tests_properties(windows-drawing-atomic PROPERTIES TIMEOUT 90)
        add_test(NAME vector-drawing-host-parity COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/windows/drawing-parity.py"
            "$<TARGET_FILE:freej>" "$<TARGET_FILE:windows-drawing-driver>")
        set_tests_properties(vector-drawing-host-parity PROPERTIES TIMEOUT 60)
        add_test(NAME show-output-parity COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/windows/show-outputs.py"
            "$<TARGET_FILE:freej>" "$<TARGET_FILE:windows-drawing-driver>")
        set_tests_properties(show-output-parity PROPERTIES TIMEOUT 90)
        add_test(NAME show-requests COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/windows/show-requests.py"
            --native "$<TARGET_FILE:freej>" --windows "$<TARGET_FILE:windows-drawing-driver>" --portable)
        set_tests_properties(show-requests PROPERTIES TIMEOUT 90)
        add_test(NAME windows-show-ticks-portable COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_show_ticks.py" "$<TARGET_FILE:windows-drawing-driver>" --portable)
        set_tests_properties(windows-show-ticks-portable PROPERTIES TIMEOUT 40)
        add_test(NAME show-global-bindings COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/windows/global-bindings.py"
            "$<TARGET_FILE:freej>" "$<TARGET_FILE:windows-drawing-driver>")
        set_tests_properties(show-global-bindings PROPERTIES TIMEOUT 90)
        add_test(NAME show-object-bindings COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/windows/object-bindings.py"
            "$<TARGET_FILE:freej>" "$<TARGET_FILE:windows-drawing-driver>")
        set_tests_properties(show-object-bindings PROPERTIES TIMEOUT 90)
        add_test(NAME windows-drawing-work COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/windows/drawing-work.py" "$<TARGET_FILE:windows-drawing-driver>"
            "${CMAKE_CURRENT_BINARY_DIR}/windows-drawing-work")
        set_tests_properties(windows-drawing-work PROPERTIES TIMEOUT 60)
        add_test(NAME windows-drawing-cues COMMAND "${Python3_EXECUTABLE}" -B
            "${CMAKE_CURRENT_SOURCE_DIR}/windows/drawing-cues.py" "$<TARGET_FILE:windows-drawing-driver>"
            "${CMAKE_CURRENT_BINARY_DIR}/windows-drawing-cues")
        set_tests_properties(windows-drawing-cues PROPERTIES TIMEOUT 30)
        add_executable(windows-drawing-conversion-driver windows/drawing-conversion.cpp
            "${PROJECT_SOURCE_DIR}/src/windows/artwork.cpp")
        target_include_directories(windows-drawing-conversion-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
        freej_link_static_profile(windows-drawing-conversion-driver)
        target_link_options(windows-drawing-conversion-driver PRIVATE "LINKER:--wrap=_Znwm")
        foreach(conversion_case IN ITEMS alpha padded dirty allocation reload)
            add_test(NAME windows-drawing-conversion-${conversion_case}
                COMMAND windows-drawing-conversion-driver ${conversion_case})
            set_tests_properties(windows-drawing-conversion-${conversion_case} PROPERTIES TIMEOUT 20)
        endforeach()
    endif()
    if(FREEJ_STRICT_STATIC)
        add_test(NAME freej-script-liquid-emblem COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test-liquid-emblem.py"
            "$<TARGET_FILE:freej-script-test>")
        set_tests_properties(freej-script-liquid-emblem PROPERTIES TIMEOUT 35)
    endif()
endif()
add_test(NAME freej-layer-formats COMMAND freej-script-test layer-formats
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/fixtures/legacy-layout/source.mkv")
set_tests_properties(freej-layer-formats PROPERTIES TIMEOUT 30 ENVIRONMENT "SDL_VIDEODRIVER=dummy")
add_test(NAME freej-script-osc COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test-osc.py" "$<TARGET_FILE:freej>")
set_tests_properties(freej-script-osc PROPERTIES TIMEOUT 25)
add_test(NAME freej-script-entrypoints COMMAND freej-script-test entrypoints)
add_test(NAME freej-script-show-unload COMMAND freej-script-test show-unload)
add_test(NAME freej-script-show-reload COMMAND freej-script-test show-reload)
add_test(NAME freej-script-object-binding-reload COMMAND freej-script-test object-binding-reload)
add_test(NAME freej-script-show-recovery COMMAND freej-script-test show-recovery)
add_test(NAME freej-script-dispatch-removal COMMAND freej-script-test dispatch-removal)
add_test(NAME freej-script-ownership COMMAND freej-script-test ownership)
add_test(NAME freej-script-dispatch-ownership COMMAND freej-script-test dispatch-ownership)
add_test(NAME freej-script-osc-ownership COMMAND freej-script-test osc-ownership)
add_test(NAME freej-script-callbacks COMMAND freej-script-test callbacks)
add_test(NAME freej-script-show-collection COMMAND freej-script-test show-collection)
add_test(NAME freej-script-scheduling COMMAND freej-script-test scheduling)
add_test(NAME freej-script-beat-events COMMAND freej-script-test beat-events
    "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/movie-av.mov")
set_tests_properties(freej-script-beat-events PROPERTIES TIMEOUT 30
    ENVIRONMENT "SDL_VIDEODRIVER=dummy;PIPEWIRE_REMOTE=freej-test-absent")
add_test(NAME freej-script-beat-lifecycle COMMAND freej-script-test beat-lifecycle)
set_tests_properties(freej-script-beat-lifecycle PROPERTIES TIMEOUT 30
    ENVIRONMENT "SDL_VIDEODRIVER=dummy;PIPEWIRE_REMOTE=freej-test-absent")
add_test(NAME freej-script-beat-transport COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_beat_transport.py" "$<TARGET_FILE:freej>"
    --driver "$<TARGET_FILE:freej-script-test>")
set_tests_properties(freej-script-beat-transport PROPERTIES TIMEOUT 90)
add_test(NAME freej-script-threaded-frames COMMAND freej-script-test threaded-frames)
add_test(NAME freej-script-running-stop COMMAND freej-script-test running-stop)
add_test(NAME freej-script-cli COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test-script-entrypoints.py" "$<TARGET_FILE:freej>")
set_tests_properties(freej-script-cli PROPERTIES TIMEOUT 35)
add_test(NAME freej-script-scroller COMMAND freej-script-test scroller
    "${PROJECT_SOURCE_DIR}/scripts/javascript/examples/text_scroller.js")
set_tests_properties(freej-script-scene freej-script-scroller
    freej-script-entrypoints freej-script-show-unload freej-script-show-reload freej-script-object-binding-reload
    freej-script-show-recovery freej-script-dispatch-removal
    freej-script-ownership freej-script-callbacks freej-script-show-collection freej-script-running-stop freej-script-threaded-frames freej-script-scheduling
    freej-script-dispatch-ownership freej-script-osc-ownership PROPERTIES TIMEOUT 20
    ENVIRONMENT "SDL_VIDEODRIVER=dummy")
set_tests_properties(freej-script-scroller PROPERTIES SKIP_RETURN_CODE 77)
set_tests_properties(movie-replay-test PROPERTIES
    ENVIRONMENT "MOVIE_TEST_CLIP=${CMAKE_CURRENT_SOURCE_DIR}/show-replay/movie-av.mov")

function(freej_audio_test target source)
    add_executable(${target} "show-replay/${source}" ${ARGN})
    target_include_directories(${target} PRIVATE "${PROJECT_SOURCE_DIR}/src/include"
        "${PROJECT_BINARY_DIR}" show-replay
        ${PIPEWIRE_INCLUDE_DIRS} ${FFTW_INCLUDE_DIRS})
    target_compile_options(${target} PRIVATE ${PIPEWIRE_CFLAGS_OTHER} ${FFTW_CFLAGS_OTHER})
    target_compile_definitions(${target} PRIVATE FREEJ_TEST_AUDIO_GRAPH)
    target_link_libraries(${target} PRIVATE Threads::Threads m)
    if(FREEJ_STRICT_STATIC)
        target_link_libraries(${target} PRIVATE "${FREEJ_NATIVE_SDK}/lib/libfftw3.a")
    else()
        target_link_libraries(${target} PRIVATE PkgConfig::FFTW)
    endif()
    add_test(NAME ${target} COMMAND ${target})
endfunction()

freej_audio_test(audio-output-contention-test audio-output-contention-test.cpp
    ../src/audio_pipewire.cpp ../src/ringbuffer.cpp)
freej_audio_test(audio-collector-test audio-collector-test.cpp ../src/audio_collector.cpp ../src/audio_fft.cpp)
freej_audio_test(audio-capture-test audio-capture-test.cpp
    ../src/audio_pipewire.cpp ../src/audio_collector.cpp ../src/audio_fft.cpp ../src/ringbuffer.cpp)
freej_audio_test(beat-capture-test beat-capture-test.cpp
    ../src/audio_pipewire.cpp ../src/audio_collector.cpp ../src/audio_fft.cpp ../src/ringbuffer.cpp)
foreach(target IN ITEMS audio-collector-test audio-capture-test beat-capture-test)
    target_sources(${target} PRIVATE ../src/beat_processor.cpp)
    target_link_libraries(${target} PRIVATE freej_btrack PkgConfig::SAMPLERATE)
endforeach()
set_tests_properties(beat-capture-test PROPERTIES TIMEOUT 45)

if(NOT FREEJ_STRICT_STATIC)
    add_executable(beat-live-driver audio/beat-live-driver.cpp)
    target_link_libraries(beat-live-driver PRIVATE libfreej)
    add_executable(beat-click-source show-replay/pulse.cpp)
    target_link_libraries(beat-click-source PRIVATE PkgConfig::PIPEWIRE Threads::Threads)
    add_test(NAME beat-live-pipewire COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/audio/beat-live.py" "${PIPEWIRE_PREFIX}/bin/pipewire"
        "${PIPEWIRE_LIBDIR}" "$<TARGET_FILE:beat-click-source>" "$<TARGET_FILE:beat-live-driver>")
    set_tests_properties(beat-live-pipewire PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 35)
    add_library(beat-timing-observer MODULE show-replay/timing-observer.cpp)
    target_link_libraries(beat-timing-observer PRIVATE libfreej ${CMAKE_DL_LIBS})
    add_test(NAME freej-script-beat-live COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/audio/beat-dispatch.py" "${PIPEWIRE_PREFIX}/bin/pipewire"
        "${PIPEWIRE_LIBDIR}" "$<TARGET_FILE:beat-click-source>" "$<TARGET_FILE:freej>"
        "$<TARGET_FILE:beat-timing-observer>")
    set_tests_properties(freej-script-beat-live PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 45)
    add_test(NAME freej-example-beat-sync COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/audio/beat-sync.py" "${PIPEWIRE_PREFIX}/bin/pipewire"
        "${PIPEWIRE_LIBDIR}" "$<TARGET_FILE:beat-click-source>" "$<TARGET_FILE:freej>"
        "$<TARGET_FILE:beat-timing-observer>"
        "${PROJECT_SOURCE_DIR}/scripts/javascript/examples/beat-sync.js")
    set_tests_properties(freej-example-beat-sync PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 25)
endif()

if(FREEJ_FREI0R_BUNDLED)
    freej_engine_test(frei0r-still-audit show-replay/still-effect-audit.cpp)
    target_include_directories(frei0r-still-audit PRIVATE "${PROJECT_SOURCE_DIR}/src")
    freej_engine_test(frei0r-still-cache show-replay/still-filter-cache.cpp)
    set_tests_properties(frei0r-still-cache PROPERTIES TIMEOUT 60
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
    set_tests_properties(frei0r-still-audit PROPERTIES TIMEOUT 30
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
    freej_engine_test(workload-filter-boundary show-replay/workload-boundary.cpp)
    set_tests_properties(workload-filter-boundary PROPERTIES TIMEOUT 30
        ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")
    freej_engine_test(frei0r-host-test show-replay/frei0r-host-test.cpp)
    target_sources(frei0r-host-test PRIVATE show-replay/builtin-fixture.c)
    if(EXISTS "${FREEJ_FREI0R_BUNDLE}/plugins.json")
        add_test(NAME frei0r-mixers COMMAND frei0r-host-test --bundled-mixers)
        set_tests_properties(frei0r-mixers PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy" TIMEOUT 30)
        add_test(NAME frei0r-controls COMMAND frei0r-host-test --bundled-controls)
        set_tests_properties(frei0r-controls PROPERTIES ENVIRONMENT "SDL_VIDEODRIVER=dummy" TIMEOUT 30)
    endif()
    add_test(NAME freej-script-effect-lifecycle COMMAND freej-script-test effect-lifecycle)
    set_tests_properties(freej-script-effect-lifecycle PROPERTIES
        ENVIRONMENT "SDL_VIDEODRIVER=dummy")
else()
    add_executable(frei0r-host-test show-replay/frei0r-host-test.cpp)
    target_include_directories(frei0r-host-test PRIVATE
        "${PROJECT_SOURCE_DIR}/src/engine" "${PROJECT_SOURCE_DIR}/lib/sdl_gfx")
    target_link_libraries(frei0r-host-test PRIVATE libfreej)
    add_test(NAME effect-replay COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test-effects.py")
    set_tests_properties(effect-replay PROPERTIES
        ENVIRONMENT "FREEJ_EFFECT_CLI=$<TARGET_FILE:freej>;CC=${CMAKE_C_COMPILER}")
    add_test(NAME freej-script-effect-lifecycle COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test-effects.py"
        --lifecycle-driver "$<TARGET_FILE:freej-script-test>")
    set_tests_properties(freej-script-effect-lifecycle PROPERTIES
        ENVIRONMENT "CC=${CMAKE_C_COMPILER}")
endif()
set_tests_properties(freej-script-effect-lifecycle PROPERTIES TIMEOUT 35)
add_test(NAME frei0r-backend COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/test-frei0r-backend.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(frei0r-backend PROPERTIES TIMEOUT 60)
if(FREEJ_FREI0R_BUNDLED)
    add_test(NAME frei0r-backend-configure COMMAND "${Python3_EXECUTABLE}"
        "${CMAKE_CURRENT_SOURCE_DIR}/test-frei0r-backend-configure.py" "${FREEJ_FREI0R_BUNDLE}")
endif()

add_test(NAME timing COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/show-replay/test_timing.py")
add_test(NAME freej-help COMMAND freej -h)
set_tests_properties(freej-help PROPERTIES PASS_REGULAR_EXPRESSION "Screens available")
add_executable(editor-mix-window-test editor/mix-window-test.cpp)
target_include_directories(editor-mix-window-test PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-mix-window-test)
else()
    target_link_libraries(editor-mix-window-test PRIVATE libfreej)
endif()
add_test(NAME edit-mix COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_mix.py" "${PROJECT_BINARY_DIR}"
    "$<TARGET_FILE:editor-mix-window-test>")
set_tests_properties(edit-mix PROPERTIES TIMEOUT 240)
add_test(NAME edit-dialogue COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_dialogue.py"
    "${PROJECT_BINARY_DIR}" "$<TARGET_FILE:editor-mix-window-test>")
set_tests_properties(edit-dialogue PROPERTIES TIMEOUT 180)
add_executable(editor-beat-index-driver editor/beat-index-driver.cpp)
target_include_directories(editor-beat-index-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
if(FREEJ_STRICT_STATIC)
    freej_link_static_profile(editor-beat-index-driver)
else()
    target_link_libraries(editor-beat-index-driver PRIVATE libfreej)
endif()
add_test(NAME edit-beat-index COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_beat_index.py"
    "$<TARGET_FILE:freej>" "$<TARGET_FILE:editor-beat-index-driver>")
set_tests_properties(edit-beat-index PROPERTIES TIMEOUT 150)
add_test(NAME edit-beat-drivers COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_beat_drivers.py"
    "$<TARGET_FILE:freej>")
set_tests_properties(edit-beat-drivers PROPERTIES TIMEOUT 120)
add_test(NAME edit-react COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_react.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(edit-react PROPERTIES TIMEOUT 240)
add_test(NAME edit-boundaries COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_boundaries.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(edit-boundaries PROPERTIES TIMEOUT 240)
add_test(NAME edit-rank COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_rank.py" "${PROJECT_BINARY_DIR}")
set_tests_properties(edit-rank PROPERTIES TIMEOUT 240)
add_test(NAME edit-verify COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_verify.py"
    "${PROJECT_BINARY_DIR}" "${editor_delivery_profile}")
set_tests_properties(edit-verify PROPERTIES TIMEOUT 240)
add_test(NAME edit-verify-long COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_verify_long.py"
    "${PROJECT_BINARY_DIR}" "${FREEJ_NATIVE_PROFILE}")
set_tests_properties(edit-verify-long PROPERTIES LABELS nightly TIMEOUT 900)
add_test(NAME edit-demo COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor/test_demo.py"
    "${PROJECT_BINARY_DIR}" "${FREEJ_NATIVE_PROFILE}")
set_tests_properties(edit-demo PROPERTIES LABELS nightly TIMEOUT 900)

# CMake installs share the build tree's install_manifest.txt even with separate prefixes.
foreach(install_test IN ITEMS blender-installed-show pdf-installed-show
        edit-audition edit-boundaries edit-demo edit-dialogue edit-effects
        edit-inventory-guide edit-inventory-unknown edit-mix edit-probe edit-rank
        edit-react edit-reference-export edit-resolve edit-scheduler-mode
        edit-text edit-tracks edit-verify edit-verify-long)
    if(TEST ${install_test})
        set_tests_properties(${install_test} PROPERTIES RESOURCE_LOCK freej-install-tree)
    endif()
endforeach()

# These tests measure wall-clock deadlines or the cadence of real playback.
foreach(timing_test IN ITEMS windows-show edit-play-audio-output edit-play-audio-transport
        edit-play-startup edit-play-startup-continuity edit-preparation-deadline edit-show-delivery)
    if(TEST ${timing_test})
        set_tests_properties(${timing_test} PROPERTIES RUN_SERIAL TRUE)
    endif()
endforeach()
