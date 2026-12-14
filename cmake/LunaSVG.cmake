function(freej_add_lunasvg)
    set(source "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/../lib/lunasvg")

    # Keep upstream options scoped here so FreeJ and other dependencies
    # retain their own linkage and configuration.
    set(BUILD_SHARED_LIBS OFF)
    set(CMAKE_POSITION_INDEPENDENT_CODE ON)
    set(USE_SYSTEM_PLUTOVG OFF)
    set(plutovg_FOUND FALSE)
    set(LUNASVG_BUILD_EXAMPLES OFF)
    set(PLUTOVG_BUILD_EXAMPLES OFF)
    set(LUNASVG_DISABLE_LOAD_SYSTEM_FONTS ON)
    set(PLUTOVG_DISABLE_FONT_FACE_CACHE_LOAD ON)
    add_subdirectory("${source}" "${CMAKE_CURRENT_BINARY_DIR}/lunasvg" EXCLUDE_FROM_ALL)

    set(notice_dir "${CMAKE_INSTALL_DOCDIR}/lunasvg")
    install(FILES "${source}/LICENSE" DESTINATION "${notice_dir}" RENAME LunaSVG-LICENSE
        COMPONENT lunasvg-notices)
    install(FILES "${source}/plutovg/LICENSE" DESTINATION "${notice_dir}" RENAME PlutoVG-LICENSE
        COMPONENT lunasvg-notices)
    install(FILES "${source}/plutovg/source/FTL.TXT" "${source}/NOTICE"
        DESTINATION "${notice_dir}" COMPONENT lunasvg-notices)
    if(FREEJ_STRICT_STATIC)
        install(TARGETS lunasvg plutovg ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}/freej-sdk")
        install(FILES "${source}/include/lunasvg.h" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/freej/lunasvg")
        install(FILES "${source}/plutovg/include/plutovg.h" DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}/freej/plutovg")
    endif()
endfunction()
