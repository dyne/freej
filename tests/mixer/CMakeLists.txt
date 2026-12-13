find_package(Python3 REQUIRED COMPONENTS Interpreter)
add_executable(mixer-portable-driver reference.cpp)
target_compile_definitions(mixer-portable-driver PRIVATE FREEJ_PORTABLE_MIXER_TEST)
if(FREEJ_STRICT_STATIC)
    # libfreej already embeds the production mixer object; do not add it twice
    # to the static profile's whole-archive link.
    freej_link_static_profile(mixer-portable-driver)
else()
    target_link_libraries(mixer-portable-driver PRIVATE freej_mixer PkgConfig::SDL_IMAGE)
endif()
add_test(NAME mixer-portable COMMAND "${Python3_EXECUTABLE}"
    "${CMAKE_CURRENT_SOURCE_DIR}/reference.py" "$<TARGET_FILE:mixer-portable-driver>"
    "${CMAKE_CURRENT_BINARY_DIR}/mixer-portable-evidence")
set_tests_properties(mixer-portable PROPERTIES TIMEOUT 30
    ENVIRONMENT "SDL_VIDEODRIVER=dummy;SDL_AUDIODRIVER=dummy")

# Generate exact object/consumer provenance for both CI jobs without relying on
# shell-specific linker tooling. The Windows host consumes this same target.
file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/mixer-link-provenance.txt"
    CONTENT "production=$<TARGET_OBJECTS:freej_mixer>\nportable=$<TARGET_FILE:mixer-portable-driver>\n")
if(NOT FREEJ_WINDOWS_LITE)
    file(GENERATE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/mixer-linux-provenance.txt"
        CONTENT "linux=$<TARGET_FILE:libfreej>\nlinux-link=$<TARGET_PROPERTY:libfreej,LINK_LIBRARIES>\n")
endif()
