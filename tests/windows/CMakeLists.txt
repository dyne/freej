cmake_minimum_required(VERSION 3.24)
project(freej_windows_probe LANGUAGES CXX)

if(NOT WIN32 OR CYGWIN OR MSYS)
    message(FATAL_ERROR "The Windows probe requires a native Windows toolchain (UCRT64 or MSVC ABI)")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "The Windows probe requires a 64-bit toolchain")
endif()
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(FREEJ_USE_CCACHE "Use ccache when no compiler launcher is configured" ON)
if(FREEJ_USE_CCACHE AND NOT DEFINED CMAKE_CXX_COMPILER_LAUNCHER)
    find_program(FREEJ_CCACHE ccache)
    if(FREEJ_CCACHE)
        set(CMAKE_CXX_COMPILER_LAUNCHER "${FREEJ_CCACHE}")
    endif()
endif()

find_package(PkgConfig REQUIRED)
# Keep these floors aligned with the root build; this probe does not link libfreej.
pkg_check_modules(SDL REQUIRED IMPORTED_TARGET sdl3>=3.4.20)
pkg_check_modules(SDL_IMAGE REQUIRED IMPORTED_TARGET sdl3-image>=3.4.8)
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET
    libavformat>=61.7.100 libavcodec>=61.19.100 libavutil>=59.39.100
    libswscale>=8.3.100 libswresample>=5.3.100)
foreach(dependency IN ITEMS SDL SDL_IMAGE FFMPEG)
    message(STATUS "${dependency} includes: ${${dependency}_INCLUDE_DIRS}")
    message(STATUS "${dependency} libraries: ${${dependency}_LINK_LIBRARIES}")
endforeach()
foreach(module IN ITEMS sdl3 sdl3-image libavformat libavcodec libavutil libswscale libswresample)
    pkg_get_variable(module_prefix "${module}" prefix)
    message(STATUS "${module}: prefix=${module_prefix}")
endforeach()
find_program(FREEJ_FFMPEG_EXECUTABLE ffmpeg)
message(STATUS "Fixture FFmpeg CLI (builder only): ${FREEJ_FFMPEG_EXECUTABLE}")

enable_testing()
add_executable(windows-libraries libraries.cpp)
target_link_libraries(windows-libraries PRIVATE
    PkgConfig::SDL PkgConfig::SDL_IMAGE PkgConfig::FFMPEG)
add_test(NAME windows-libraries COMMAND windows-libraries
    "${CMAKE_CURRENT_BINARY_DIR}/alpha.png")
set_tests_properties(windows-libraries PROPERTIES TIMEOUT 20
    ENVIRONMENT "SDL_VIDEO_DRIVER=dummy;SDL_AUDIO_DRIVER=dummy")

find_package(Threads REQUIRED)
add_executable(windows-decoder decoder.cpp ../../src/media/movie_decoder.cpp)
target_include_directories(windows-decoder PRIVATE ../../src/media)
target_link_libraries(windows-decoder PRIVATE PkgConfig::FFMPEG Threads::Threads)
if(MINGW)
    target_link_options(windows-decoder PRIVATE -municode)
endif()
add_test(NAME windows-decoder COMMAND windows-decoder
    "${CMAKE_CURRENT_SOURCE_DIR}/../../doc/editor-demo/interview.mov"
    "${CMAKE_CURRENT_BINARY_DIR}/decoder-fixtures")
set_tests_properties(windows-decoder PROPERTIES TIMEOUT 120)

include(EngineProbe.cmake)
