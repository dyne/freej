cmake_minimum_required(VERSION 3.20)
project(FreeJWasiWeb LANGUAGES C CXX)

include(GNUInstallDirs)
include(../../cmake/LunaSVG.cmake)
# This reactor uses the single-threaded WASI SDK. Its C11 thread header is
# present even though the non-threaded libc cannot link the mutex functions.
set(HAVE_THREADS_H OFF)
set(CMAKE_DISABLE_FIND_PACKAGE_Threads TRUE)
freej_add_lunasvg()
target_compile_options(lunasvg PRIVATE -fno-exceptions)
# PlutoVG's FreeType rasterizer uses setjmp, as do the pinned WASI Cairo
# scan converters. Select the same standardized Wasm exception encoding.
target_compile_options(plutovg PRIVATE
    -fwasm-exceptions "SHELL:-mllvm -wasm-enable-sjlj" "SHELL:-mllvm -wasm-use-legacy-eh=false")

add_executable(freej-web scene.cpp scene_svg.cpp ../vector_painter.cpp ../geo_path.cpp ../svg_document.cpp)
set_target_properties(freej-web PROPERTIES SUFFIX ".wasm")
target_compile_features(freej-web PRIVATE cxx_std_20)
target_compile_definitions(freej-web PRIVATE XP_UNIX)
target_compile_options(freej-web PRIVATE -fno-exceptions)
target_include_directories(freej-web SYSTEM PRIVATE "${MOZJS_INCLUDE}")
target_include_directories(freej-web PRIVATE
    "${SMOKE_BUILD}/source/include" "${SMOKE_BUILD}"
    "${SMOKE_BUILD}/graphics/install/include/cairo" .. ../include)
set(graphics "${SMOKE_BUILD}/graphics/install/lib")
set(frei0r_archive "${SMOKE_BUILD}/bundle/libfrei0r-bundle-static.a")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${frei0r_archive}")
# Debug sections contain build paths. Hash the exact archive used by the
# reactor after removing those sections with the existing WASI toolchain.
if(CMAKE_OBJCOPY)
    set(stripped "${CMAKE_CURRENT_BINARY_DIR}/frei0r-stripped.a.tmp")
    execute_process(COMMAND "${CMAKE_OBJCOPY}" --strip-debug "${frei0r_archive}" "${stripped}"
        RESULT_VARIABLE strip_status ERROR_QUIET)
    if(strip_status STREQUAL "0")
        set(frei0r_archive "${CMAKE_CURRENT_BINARY_DIR}/frei0r-stripped.a")
        execute_process(COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${stripped}" "${frei0r_archive}"
            COMMAND_ERROR_IS_FATAL ANY)
        file(REMOVE "${stripped}")
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${frei0r_archive}")
    endif()
endif()
file(SHA256 "${frei0r_archive}" frei0r_digest)
set(frei0r_sources_verified 1)
foreach(provider IN ITEMS invert0r sobel)
    if(provider STREQUAL "invert0r")
        set(source_ext c)
        set(expected 73b3de996a6b3e897c763550a376bf9f0bf26f1b035aee8106b2ca07d8b0756d)
    else()
        set(source_ext cpp)
        set(expected 20ce66e8617c94c479979277091dcfffb6cf6493792e6c568a35081e54b17ac3)
    endif()
    set(source "${SMOKE_BUILD}/source/src/filter/${provider}/${provider}.${source_ext}")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}")
    if(EXISTS "${source}")
        file(SHA256 "${source}" actual)
        if(NOT actual STREQUAL expected)
            set(frei0r_sources_verified 0)
        endif()
    else()
        set(frei0r_sources_verified 0)
    endif()
endforeach()
target_compile_definitions(freej-web PRIVATE "FREEJ_WASI_FREI0R_SHA256=\"${frei0r_digest}\""
    "FREEJ_WASI_FREI0R_SOURCES_VERIFIED=${frei0r_sources_verified}")
target_link_libraries(freej-web PRIVATE
    "${MOZJS_LIBRARY}" "${frei0r_archive}"
    "${graphics}/libcairo.a" "${graphics}/libpixman-1.a" "${graphics}/libgavl.a"
    lunasvg::lunasvg plutovg::plutovg
    wasi-emulated-process-clocks wasi-emulated-getpid wasi-emulated-signal wasi-emulated-mman setjmp)
target_link_options(freej-web PRIVATE
    -mexec-model=reactor -Wl,--strip-debug,-z,stack-size=2097152,--wrap=sbrk)
foreach(symbol IN ITEMS freej_init freej_init_hd freej_source freej_load freej_frame freej_frame_input
        freej_frame_graph freej_frame_pixels freej_plugin_updates freej_svg_rasters freej_svg_unpacks
        freej_error freej_inventory freej_effect_audit freej_close)
    target_link_options(freej-web PRIVATE "-Wl,--export=${symbol}")
endforeach()
