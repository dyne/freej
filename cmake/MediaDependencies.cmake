# Shared floors for production media and its qualification probes.
pkg_check_modules(SDL REQUIRED IMPORTED_TARGET sdl3>=3.4.20)
pkg_check_modules(SDL_IMAGE REQUIRED IMPORTED_TARGET sdl3-image>=3.4.8)
set(freej_movie_modules
    libavcodec>=61.19.100 libavformat>=61.7.100 libavutil>=59.39.100
    libswscale>=8.3.100 libswresample>=5.3.100)
pkg_check_modules(MOVIE_FFMPEG REQUIRED IMPORTED_TARGET ${freej_movie_modules})
# Match the compatibility graph's relocatable runtime policy for this new edge.
get_target_property(movie_link_options PkgConfig::MOVIE_FFMPEG INTERFACE_LINK_OPTIONS)
if(movie_link_options)
    list(FILTER movie_link_options EXCLUDE REGEX "^-Wl,-rpath[,=]")
    set_property(TARGET PkgConfig::MOVIE_FFMPEG PROPERTY INTERFACE_LINK_OPTIONS "${movie_link_options}")
endif()
set(freej_ffmpeg_modules ${freej_movie_modules})
if(NOT FREEJ_WINDOWS_LITE)
    list(APPEND freej_ffmpeg_modules libavfilter>=10.5.100)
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
