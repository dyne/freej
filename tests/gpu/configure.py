#!/usr/bin/env python3
"""Hermetic build selection controls; no installed GPU SDK or device required."""
from pathlib import Path
import subprocess
import shutil
import platform
import tempfile

repo = Path(__file__).resolve().parents[2]
controls = 0
def require(condition, message):
    if not condition:
        raise RuntimeError(message)
with tempfile.TemporaryDirectory(prefix="freej-gpu-configure-") as temporary:
    root = Path(temporary)
    source = root / "source"
    source.mkdir()
    include = source / 'include/SDL3'
    include.mkdir(parents=True)
    header = include / 'SDL_gpu.h'
    header.write_text('#error GPU headers deliberately unavailable\n')
    (source / "CMakeLists.txt").write_text('''cmake_minimum_required(VERSION 3.24)
project(GpuSelection CXX)
if(NOT NO_SDL)
  add_library(PkgConfig::SDL INTERFACE IMPORTED)
  set_property(TARGET PkgConfig::SDL PROPERTY INTERFACE_INCLUDE_DIRECTORIES "${CMAKE_CURRENT_SOURCE_DIR}/include")
endif()
set(FREEJ_GPU_SHADER_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/shaders")
set(old_try_compile_type "${CMAKE_TRY_COMPILE_TARGET_TYPE}")
if(DEFINED CMAKE_TRY_COMPILE_TARGET_TYPE)
  set(had_try_compile_type TRUE)
endif()
include("''' + (repo / 'cmake/GpuBackend.cmake').as_posix() + '''")
if(NOT old_try_compile_type STREQUAL "${CMAKE_TRY_COMPILE_TARGET_TYPE}")
  message(FATAL_ERROR "probe changed try_compile type")
endif()
if(NOT had_try_compile_type AND DEFINED CMAKE_TRY_COMPILE_TARGET_TYPE)
  message(FATAL_ERROR "probe defined try_compile type")
endif()
file(WRITE "${CMAKE_BINARY_DIR}/result" "${FREEJ_GPU_RESOLVED};${FREEJ_GPU_VULKAN_RESOLVED};${FREEJ_GPU_EFFECTS_RESOLVED}")
''')
    def configure(name, options=(), expected="OFF;OFF;OFF", failure=None):
        global controls
        build = root / name
        result = subprocess.run(['cmake', '-S', str(source), '-B', str(build),
                                 *options], capture_output=True, text=True, timeout=30)
        output = ' '.join((result.stdout + result.stderr).split())
        if failure:
            require(result.returncode != 0 and failure in output, output)
        else:
            require(result.returncode == 0, output)
            require((build / 'result').read_text() == expected, output)
        controls += 1
        return output
    configure('invalid', ['-DFREEJ_GPU=maybe'], failure='FREEJ_GPU must be AUTO, ON or OFF')
    configure('invalid-vulkan', ['-DFREEJ_GPU_VULKAN=maybe'], failure='FREEJ_GPU_VULKAN must be ON or OFF')
    configure('invalid-effects', ['-DFREEJ_GPU_EFFECTS=maybe'], failure='FREEJ_GPU_EFFECTS must be ON or OFF')
    output = configure('off', ['-DFREEJ_GPU=OFF', '-DNO_SDL=ON'])
    require('FREEJ_GPU_SDL_LINKS' not in output and 'disabled by request' in output, output)
    configure('no-target', ['-DFREEJ_GPU=ON', '-DNO_SDL=ON'], failure='selected SDL target is unavailable')
    configure('headers', ['-DFREEJ_GPU=ON'], failure='SDL GPU compile/link probe failed')
    header.write_text('''#pragma once
inline void SDL_CreateGPUDevice() {}
inline void SDL_CreateGPUShader() {}
inline void SDL_CreateGPUGraphicsPipeline() {}
inline void SDL_CreateGPUComputePipeline() {}
inline void SDL_AcquireGPUCommandBuffer() {}
inline void SDL_SubmitGPUCommandBuffer() {}
inline void SDL_DownloadFromGPUTexture() {}
inline void SDL_DownloadFromGPUBuffer() {}
inline void SDL_WaitForGPUFences() {}
''')
    configure('missing-shaders', ['-DFREEJ_GPU=ON'], failure='embedded shader inputs are unavailable')
    output = configure('auto')
    require('embedded shader inputs are unavailable' in output and 'runtime availability: unprobed' in output, output)
    shutil.copytree(repo / 'src/gpu/shaders', source / 'shaders')
    configure('available', ['-DFREEJ_GPU=ON', '-DFREEJ_GPU_EFFECTS=OFF'], expected='ON;ON;OFF')
    glibc = platform.system() == 'Linux' and platform.libc_ver()[0] == 'glibc'
    configure('available-auto', expected='ON;ON;ON' if glibc else 'ON;ON;OFF')
    configure('linux-shared', ['-DCMAKE_SYSTEM_NAME=Linux', '-DFREEJ_TARGET_GLIBC=ON'], expected='ON;ON;ON')
    configure('linux-musl', ['-DCMAKE_SYSTEM_NAME=Linux', '-DFREEJ_TARGET_GLIBC=OFF'], expected='ON;ON;OFF')
    configure('windows-opt-out', ['-DFREEJ_WINDOWS_LITE=ON', '-DFREEJ_GPU_EFFECTS=OFF'], expected='ON;ON;OFF')
    configure('effects', ['-DFREEJ_GPU_EFFECTS=ON'], expected='ON;ON;ON')
    configure('no-vulkan', ['-DFREEJ_GPU_VULKAN=OFF'])
    configure('require-no-vulkan', ['-DFREEJ_GPU=ON', '-DFREEJ_GPU_VULKAN=OFF'], failure='no shader format enabled')
    strict = configure('strict', ['-DFREEJ_STRICT_STATIC=ON'])
    require('EFFECTS requested=OFF resolved=OFF' in strict, strict)
    configure('strict-on', ['-DFREEJ_STRICT_STATIC=ON', '-DFREEJ_GPU=ON'], failure='strict static remains CPU-only')
    configure('windows-lite-auto', ['-DFREEJ_WINDOWS_LITE=ON', '-DFREEJ_TARGET_GLIBC=OFF'], expected='ON;ON;ON')
    configure('windows-lite-off', ['-DFREEJ_WINDOWS_LITE=ON', '-DFREEJ_GPU=OFF'])
    configure('windows-lite-required', ['-DFREEJ_WINDOWS_LITE=ON', '-DFREEJ_GPU=ON'], expected='ON;ON;ON')
    configure('cross', ['-DCMAKE_SYSTEM_NAME=Linux', '-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY'],
              expected='ON;ON;ON' if glibc else 'ON;ON;OFF')
    # Remove definitions, retain declarations: static-library try_compile would falsely pass.
    header.write_text(header.read_text().replace('inline void ', 'void ').replace('() {}', '();'))
    configure('cross-missing-link', ['-DFREEJ_GPU=ON', '-DCMAKE_SYSTEM_NAME=Linux',
                                    '-DCMAKE_TRY_COMPILE_TARGET_TYPE=STATIC_LIBRARY'], failure='SDL GPU compile/link probe failed')
    configure('available', ['-DFREEJ_GPU=ON'], failure='SDL GPU compile/link probe failed')
print(f'gpu-configure: {controls} controls passed; no target executables run')
