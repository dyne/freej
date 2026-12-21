# Shared floors for production media and its qualification probes.
pkg_check_modules(SDL REQUIRED IMPORTED_TARGET sdl3>=3.4.20)
pkg_check_modules(SDL_IMAGE REQUIRED IMPORTED_TARGET sdl3-image>=3.4.8)
if(NOT FREEJ_WINDOWS_LITE)
    pkg_check_modules(SDL_TTF REQUIRED IMPORTED_TARGET sdl3-ttf>=3.2.2)
endif()

set(FREEJ_SDL3_LINKAGE AUTO CACHE STRING "Compatibility SDL3 linkage: AUTO, SHARED or STATIC")
set_property(CACHE FREEJ_SDL3_LINKAGE PROPERTY STRINGS AUTO SHARED STATIC)
if(NOT FREEJ_SDL3_LINKAGE STREQUAL "AUTO")
    if(NOT FREEJ_NATIVE_PROFILE STREQUAL "compatibility")
        message(FATAL_ERROR "FREEJ_SDL3_LINKAGE requires the compatibility profile")
    endif()
    if(FREEJ_SDL3_LINKAGE STREQUAL "STATIC")
        # Upstream CMake targets carry the archives' private dependencies.
        find_package(SDL3 3.4.20 CONFIG REQUIRED COMPONENTS SDL3-static)
        find_package(SDL3_image 3.4.8 CONFIG REQUIRED COMPONENTS SDL3_image-static)
        find_package(SDL3_ttf 3.2.2 CONFIG REQUIRED COMPONENTS SDL3_ttf-static)
        set_property(TARGET PkgConfig::SDL PROPERTY INTERFACE_LINK_LIBRARIES SDL3::SDL3-static)
        set_property(TARGET PkgConfig::SDL_IMAGE PROPERTY INTERFACE_LINK_LIBRARIES SDL3_image::SDL3_image-static)
        set_property(TARGET PkgConfig::SDL_TTF PROPERTY INTERFACE_LINK_LIBRARIES SDL3_ttf::SDL3_ttf-static)
    elseif(FREEJ_SDL3_LINKAGE STREQUAL "SHARED")
        foreach(module IN ITEMS SDL SDL_IMAGE SDL_TTF)
            list(GET ${module}_LINK_LIBRARIES 0 sdl_library)
            if(NOT IS_ABSOLUTE "${sdl_library}" OR NOT sdl_library MATCHES "(\\.so(\\.[0-9]+)*|\\.dylib)$")
                message(FATAL_ERROR "FREEJ_SDL3_LINKAGE=SHARED requires a shared ${module} library")
            endif()
        endforeach()
    else()
        message(FATAL_ERROR "FREEJ_SDL3_LINKAGE must be AUTO, SHARED or STATIC")
    endif()
endif()
set(freej_movie_modules
    libavcodec>=61.19.100 libavformat>=61.7.100 libavutil>=59.39.100
    libswscale>=8.3.100 libswresample>=5.3.100)
set(freej_avfilter_module libavfilter>=10.5.100)
if(FREEJ_USE_SYSTEM_FFMPEG)
    if(NOT FREEJ_NATIVE_PROFILE STREQUAL "compatibility")
        message(FATAL_ERROR "FREEJ_USE_SYSTEM_FFMPEG requires the compatibility profile")
    endif()
    set(freej_movie_modules
        libavcodec>=60.31.102 libavformat>=60.16.100 libavutil>=58.29.100
        libswscale>=7.5.100 libswresample>=4.12.100)
    set(freej_avfilter_module libavfilter>=9.12.100)
endif()
pkg_check_modules(MOVIE_FFMPEG REQUIRED IMPORTED_TARGET ${freej_movie_modules})
# Match the compatibility graph's relocatable runtime policy for this new edge.
get_target_property(movie_link_options PkgConfig::MOVIE_FFMPEG INTERFACE_LINK_OPTIONS)
if(movie_link_options)
    list(FILTER movie_link_options EXCLUDE REGEX "^-Wl,-rpath[,=]")
    set_property(TARGET PkgConfig::MOVIE_FFMPEG PROPERTY INTERFACE_LINK_OPTIONS "${movie_link_options}")
endif()
set(freej_ffmpeg_modules ${freej_movie_modules})
if(NOT FREEJ_WINDOWS_LITE)
    list(APPEND freej_ffmpeg_modules ${freej_avfilter_module})
endif()
# Keep the full media package identity and static closure for existing consumers.
pkg_check_modules(FFMPEG REQUIRED IMPORTED_TARGET ${freej_ffmpeg_modules})

add_library(freej_movie_dependencies INTERFACE)
if(FREEJ_STRICT_STATIC)
    # Final static consumers resolve archives in the profile's RESCAN group.
    # Do not introduce pkg-config's dynamic library paths through an object target.
    target_include_directories(freej_movie_dependencies SYSTEM INTERFACE
        "$<TARGET_PROPERTY:PkgConfig::MOVIE_FFMPEG,INTERFACE_INCLUDE_DIRECTORIES>")
    target_compile_options(freej_movie_dependencies INTERFACE
        "$<TARGET_PROPERTY:PkgConfig::MOVIE_FFMPEG,INTERFACE_COMPILE_OPTIONS>")
else()
    target_link_libraries(freej_movie_dependencies INTERFACE PkgConfig::MOVIE_FFMPEG)
endif()
target_link_libraries(freej_movie_dependencies INTERFACE Threads::Threads)

add_library(freej_media_dependencies INTERFACE)
target_link_libraries(freej_media_dependencies INTERFACE
    PkgConfig::SDL PkgConfig::SDL_IMAGE freej_movie_dependencies)
