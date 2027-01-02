# These probes use the same production targets as the Windows host.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    message(FATAL_ERROR "Configure FreeJ from the repository root with FREEJ_NATIVE_PROFILE=windows-lite")
endif()

foreach(dependency IN ITEMS SDL SDL_IMAGE MOVIE_FFMPEG)
    message(STATUS "${dependency} includes: ${${dependency}_INCLUDE_DIRS}")
    message(STATUS "${dependency} libraries: ${${dependency}_LINK_LIBRARIES}")
endforeach()

add_executable(windows-libraries libraries.cpp)
target_link_libraries(windows-libraries PRIVATE freej_media_dependencies)
add_test(NAME windows-libraries COMMAND windows-libraries
    "${CMAKE_CURRENT_BINARY_DIR}/alpha.png")
set_tests_properties(windows-libraries PROPERTIES TIMEOUT 20
    ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy")

add_executable(windows-decoder decoder.cpp)
target_link_libraries(windows-decoder PRIVATE freej_movie_decoder)
if(MINGW)
    target_link_options(windows-decoder PRIVATE -municode)
endif()
add_test(NAME windows-decoder COMMAND windows-decoder
    "${PROJECT_SOURCE_DIR}/doc/editor-demo/interview.mov"
    "${CMAKE_CURRENT_BINARY_DIR}/decoder-fixtures")
set_tests_properties(windows-decoder PROPERTIES TIMEOUT 120)

add_executable(windows-decode-policy ../gpu/decode_policy.cpp)
target_include_directories(windows-decode-policy PRIVATE "${PROJECT_BINARY_DIR}")
target_link_libraries(windows-decode-policy PRIVATE freej_movie_decoder freej_movie_dependencies)
add_test(NAME windows-decode-policy COMMAND windows-decode-policy
    "${PROJECT_SOURCE_DIR}/tests/show-replay/movie-av.mov")
set_tests_properties(windows-decode-policy PROPERTIES TIMEOUT 20
    ENVIRONMENT "FREEJ_MOVIE_DECODE=d3d11va;FREEJ_MOVIE_DEVICE=fixture")

set(FREEJ_WINDOWS_ENGINE_FILTER_ID brightness CACHE STRING "Packaged parameterized filter ID to exercise")
add_executable(windows-engine-probe engine.cpp)
target_link_libraries(windows-engine-probe PRIVATE
    freej_mozjs freej_filters freej_mixer freej_media_dependencies)
add_test(NAME windows-engine-probe COMMAND windows-engine-probe "${FREEJ_WINDOWS_ENGINE_FILTER_ID}")
set_tests_properties(windows-engine-probe PROPERTIES TIMEOUT 60)

find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_executable(windows-embed embed.c)
target_link_libraries(windows-embed PRIVATE freej_sdk)
set_target_properties(windows-embed PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/src")
file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/embed")
configure_file("${PROJECT_SOURCE_DIR}/doc/windows-sdk/show.js" embed/show.js COPYONLY)
add_test(NAME windows-embed COMMAND windows-embed)
set_tests_properties(windows-embed PROPERTIES TIMEOUT 60
    WORKING_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/embed"
    ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy;FREI0R_PATH=")
include("${CMAKE_CURRENT_SOURCE_DIR}/pacing.cmake")
# This is the actual windows-lite test entry point. Keep the diagnostic driver
# independent of Unix live/show flags and /dev/full fixtures.
find_package(Threads REQUIRED)
add_executable(frame-diagnostics-driver ../show-replay/frame-diagnostics.cpp)
target_include_directories(frame-diagnostics-driver PRIVATE "${PROJECT_SOURCE_DIR}/src")
target_compile_features(frame-diagnostics-driver PRIVATE cxx_std_20)
target_link_libraries(frame-diagnostics-driver PRIVATE Threads::Threads)
foreach(diagnostics_case IN ITEMS disabled wide paths)
    add_test(NAME frame-diagnostics-${diagnostics_case} COMMAND frame-diagnostics-driver ${diagnostics_case})
    set_tests_properties(frame-diagnostics-${diagnostics_case} PROPERTIES TIMEOUT 20)
endforeach()
# Opt in on a machine with a real Vulkan display. Headless CI uses SDL dummy.
if(FREEJ_GPU_VULKAN_RESOLVED)
    add_executable(windows-live-placement EXCLUDE_FROM_ALL live-placement.cpp
        ../../src/geometry.cpp ../../src/engine/frame_storage.cpp
        ../../src/gpu/device_owner.cpp ../../src/gpu/device_policy.cpp
        ../../src/gpu/resources.cpp ../../src/gpu/upload.cpp ../../src/gpu/history.cpp
        ../../src/gpu/placement.cpp ../../src/gpu/show_live.cpp)
    target_include_directories(windows-live-placement PRIVATE "${PROJECT_BINARY_DIR}" "${PROJECT_SOURCE_DIR}/src")
    target_compile_definitions(windows-live-placement PRIVATE FREEJ_WINDOWS_SHOW_HOST)
    if(FREEJ_GPU_EFFECTS_RESOLVED)
        target_sources(windows-live-placement PRIVATE ../../src/gpu/spatial_gpu.cpp ../../src/gpu/spatial.cpp)
        target_compile_definitions(windows-live-placement PRIVATE FREEJ_NATIVE_GPU_EFFECTS=1)
    endif()
    target_link_libraries(windows-live-placement PRIVATE freej_gpu freej_mixer freej_dependencies)
endif()
add_executable(gpu-windows-policy ../gpu/windows_policy.cpp)
target_include_directories(gpu-windows-policy PRIVATE "${PROJECT_SOURCE_DIR}/src")
add_test(NAME gpu-platforms-windows COMMAND gpu-windows-policy)
set_tests_properties(gpu-platforms-windows PROPERTIES TIMEOUT 10)
add_test(NAME gpu-platforms-windows-smoke COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../gpu/windows_smoke.py")
set_tests_properties(gpu-platforms-windows-smoke PROPERTIES TIMEOUT 10)
find_program(FREEJ_FIXTURE_FFMPEG ffmpeg REQUIRED)
add_test(NAME windows-live-cli COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/pacing.py" --freej "$<TARGET_FILE:freej>"
    --ffmpeg "${FREEJ_FIXTURE_FFMPEG}" --scratch "${CMAKE_CURRENT_BINARY_DIR}/pacing")
set_tests_properties(windows-live-cli PROPERTIES TIMEOUT 90)
add_test(NAME windows-playback COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/playback.py" --freej "$<TARGET_FILE:freej>"
    --ffmpeg "${FREEJ_FIXTURE_FFMPEG}" --scratch "${CMAKE_CURRENT_BINARY_DIR}/playback")
set_tests_properties(windows-playback PROPERTIES TIMEOUT 90
    ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy")

add_test(NAME windows-mix COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/mix.py" --freej "$<TARGET_FILE:freej>"
    --ffmpeg "${FREEJ_FIXTURE_FFMPEG}" --scratch "${CMAKE_CURRENT_BINARY_DIR}/mix")
set_tests_properties(windows-mix PROPERTIES TIMEOUT 90
    ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy")

add_executable(workload-filter-boundary ../show-replay/workload-boundary.cpp)
target_include_directories(workload-filter-boundary PRIVATE "${PROJECT_SOURCE_DIR}/src/engine")
target_link_libraries(workload-filter-boundary PRIVATE freej_filters freej_mixer)
add_test(NAME workload-filter-boundary COMMAND workload-filter-boundary)
set_tests_properties(workload-filter-boundary PROPERTIES TIMEOUT 30 ENVIRONMENT "FREI0R_PATH=")

add_executable(windows-bundle bundle.cpp ../../src/editor/json.cpp)
set_target_properties(windows-bundle windows-engine-probe workload-filter-boundary PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${PROJECT_BINARY_DIR}/src")
target_link_libraries(windows-bundle PRIVATE freej_filters freej_mixer)
add_test(NAME windows-bundle COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/bundle.py"
    --probe "$<TARGET_FILE:windows-bundle>" --stage "${FREEJ_FREI0R_INCLUDE}"
    --freej "$<TARGET_FILE:freej>" --ffmpeg "${FREEJ_FIXTURE_FFMPEG}"
    --scratch "${CMAKE_CURRENT_BINARY_DIR}/bundle")
set_tests_properties(windows-bundle PROPERTIES TIMEOUT 90
    ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy;FREI0R_PATH=;FREEJ_PLUGIN_PATH=;HOME=")

add_library(windows-frei0r-test-filter MODULE frei0r-dll.c)
add_library(windows-frei0r-test-source MODULE frei0r-dll.c)
add_library(windows-frei0r-test-failure MODULE frei0r-dll.c)
target_compile_definitions(windows-frei0r-test-failure PRIVATE TEST_INIT_FAILURE)
foreach(fixture windows-frei0r-test-filter windows-frei0r-test-source windows-frei0r-test-failure)
    target_include_directories(${fixture} PRIVATE "${FREEJ_FREI0R_INCLUDE}")
endforeach()
target_compile_definitions(windows-frei0r-test-source PRIVATE TEST_SOURCE)
add_test(NAME windows-frei0r-dll COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/frei0r-dll.py"
    --freej "$<TARGET_FILE:freej>" --ffmpeg "${FREEJ_FIXTURE_FFMPEG}"
    --filter "$<TARGET_FILE:windows-frei0r-test-filter>" --source "$<TARGET_FILE:windows-frei0r-test-source>"
    --failure "$<TARGET_FILE:windows-frei0r-test-failure>"
    --scratch "${CMAKE_CURRENT_BINARY_DIR}/frei0r-dll")
set_tests_properties(windows-frei0r-dll PROPERTIES TIMEOUT 90)

add_test(NAME image-analysis COMMAND "${Python3_EXECUTABLE}"
    "${PROJECT_SOURCE_DIR}/tests/image-analysis.py" "$<TARGET_FILE:freej>")
set_tests_properties(image-analysis PROPERTIES TIMEOUT 90)
add_test(NAME windows-editor COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/editor.py"
    "$<TARGET_FILE:freej>" "$<TARGET_FILE:freej_sdk>" "${FREEJ_FIXTURE_FFMPEG}")
set_tests_properties(windows-editor PROPERTIES TIMEOUT 120)
add_test(NAME windows-show COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/show.py"
    --freej "$<TARGET_FILE:freej>" --ffmpeg "${FREEJ_FIXTURE_FFMPEG}" --platform windows
    --scratch "${CMAKE_CURRENT_BINARY_DIR}/show")
set_tests_properties(windows-show PROPERTIES TIMEOUT 90 ENVIRONMENT "FREI0R_PATH=")
find_program(FREEJ_FIXTURE_FFPROBE ffprobe REQUIRED)
add_test(NAME show-requests COMMAND "${Python3_EXECUTABLE}" -B
    "${CMAKE_CURRENT_SOURCE_DIR}/show-requests.py"
    --windows "$<TARGET_FILE:freej>" --ffprobe "${FREEJ_FIXTURE_FFPROBE}")
set_tests_properties(show-requests PROPERTIES TIMEOUT 90 ENVIRONMENT "FREI0R_PATH=")

find_program(FREEJ_TEST_PWSH pwsh HINTS "$ENV{ProgramFiles}/PowerShell/7" REQUIRED)
add_test(NAME windows-powershell-help COMMAND "${FREEJ_TEST_PWSH}" -NoProfile -File
    "${CMAKE_CURRENT_SOURCE_DIR}/powershell-help.ps1" -FreeJ "$<TARGET_FILE:freej>")
set_tests_properties(windows-powershell-help PROPERTIES TIMEOUT 20)

# Hosted Windows CI exercises the Win32 presenter in addition to the portable
# dummy-driver composition checks. Local builds can run artwork.py --desktop.
if(DEFINED ENV{GITHUB_ACTIONS})
    set(freej_artwork_desktop --desktop)
endif()
add_test(NAME windows-artwork COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/artwork.py" --freej "$<TARGET_FILE:freej>"
    --ffmpeg "${FREEJ_FIXTURE_FFMPEG}" --repo "${PROJECT_SOURCE_DIR}"
    --scratch "${CMAKE_CURRENT_BINARY_DIR}/artwork" $<$<BOOL:${FREEJ_WITH_LUNASVG}>:--svg> ${freej_artwork_desktop}
    COMMAND_EXPAND_LISTS)
set_tests_properties(windows-artwork PROPERTIES TIMEOUT 90)
