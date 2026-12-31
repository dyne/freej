include_guard(GLOBAL)
if(NOT FREEJ_WINDOWS_LITE)
    return()
endif()
if(IS_ABSOLUTE "${CMAKE_INSTALL_BINDIR}" OR CMAKE_INSTALL_BINDIR MATCHES "(^|[/\\\\])\\.\\.([/\\\\]|$)")
    message(FATAL_ERROR "The portable CMAKE_INSTALL_BINDIR must be relative and contained in the install prefix")
endif()

find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(_freej_compiler_bin "${CMAKE_C_COMPILER}" DIRECTORY)
get_filename_component(_freej_default_ucrt "${_freej_compiler_bin}" DIRECTORY)
set(FREEJ_WINDOWS_RUNTIME_PREFIX "${_freej_default_ucrt}" CACHE PATH "Selected UCRT64 runtime prefix")
find_program(FREEJ_WINDOWS_OBJDUMP objdump HINTS "${FREEJ_WINDOWS_RUNTIME_PREFIX}/bin" NO_DEFAULT_PATH REQUIRED)
set(FREEJ_WINDOWS_MOZJS_NOTICES "${FREEJ_MOZJS_STAGE}/share/${FREEJ_MOZJS_LIBRARY}/notices" CACHE PATH "Mozilla source license notices")
configure_file("${CMAKE_CURRENT_LIST_DIR}/WindowsPortableInstall.cmake.in"
    "${PROJECT_BINARY_DIR}/WindowsPortableInstall.cmake" @ONLY)
# Include the skill in the hashed runtime before generating the ZIP and Setup.
set(freej_skill "share/doc/freej/skills/freej")
include("${CMAKE_CURRENT_LIST_DIR}/InstallSkill.cmake")
install(SCRIPT "${PROJECT_BINARY_DIR}/WindowsPortableInstall.cmake")

set(FREEJ_WINDOWS_ARCHIVE_NAME "freej-${PROJECT_VERSION}-windows-x86_64")
set(freej_windows_stage "${PROJECT_BINARY_DIR}/${FREEJ_WINDOWS_ARCHIVE_NAME}")
add_custom_target(windows-portable-stage
    COMMAND "${CMAKE_COMMAND}" --install "${PROJECT_BINARY_DIR}"
        --config "$<CONFIG>" --prefix "${freej_windows_stage}"
    DEPENDS freej USES_TERMINAL VERBATIM)
add_custom_target(windows-portable-zip
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/windows/portable-package.py"
        archive --stage "${freej_windows_stage}"
        --output "${PROJECT_BINARY_DIR}/${FREEJ_WINDOWS_ARCHIVE_NAME}.zip"
    DEPENDS windows-portable-stage USES_TERMINAL VERBATIM)
add_custom_target(windows-sdk-zip
    COMMAND "${Python3_EXECUTABLE}" "${PROJECT_SOURCE_DIR}/tests/windows/portable-package.py"
        sdk --stage "${freej_windows_stage}" --repo "${PROJECT_SOURCE_DIR}"
        --dll "$<TARGET_FILE:freej_sdk>" --implib "$<TARGET_LINKER_FILE:freej_sdk>"
        --objdump "${FREEJ_WINDOWS_OBJDUMP}" --llvm "${FREEJ_WINDOWS_LLVM_BIN}"
        --output "${PROJECT_BINARY_DIR}/${FREEJ_WINDOWS_ARCHIVE_NAME}-sdk.zip"
    DEPENDS windows-portable-stage freej_sdk USES_TERMINAL VERBATIM)
add_custom_target(win-installer
    COMMAND pwsh -NoProfile -File "${PROJECT_SOURCE_DIR}/tests/windows/build-installer.ps1"
        -Script "${PROJECT_BINARY_DIR}/freej-installer.iss"
        -Stage "${freej_windows_stage}" -Output "${PROJECT_BINARY_DIR}"
    DEPENDS windows-portable-stage USES_TERMINAL VERBATIM)
