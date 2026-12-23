"""Exercise the configure contract without requiring a graphics driver or SDK."""
import pathlib
import subprocess
import sys
import tempfile

root = pathlib.Path(__file__).resolve().parents[2]
cmake = sys.argv[1]
checks = 0
for strict in ("OFF", "ON"):
    for blender in ("OFF", "ON"):
        for vulkan in ("OFF", "ON"):
            command = [cmake, f"-DFREEJ_STRICT_STATIC={strict}",
                       f"-DFREEJ_WITH_BLENDER={blender}",
                       f"-DRAY_ENABLE_VK_IMPL={vulkan}", "-P",
                       str(root / "cmake/RayCapabilities.cmake")]
            result = subprocess.run(command, capture_output=True, text=True)
            output = " ".join((result.stdout + result.stderr).split())
            if vulkan == "ON":
                assert result.returncode != 0, command
                for diagnostic in ("Ray Vulkan unavailable", "791c0937",
                                   "internal/RendererVK.h", "shaders",
                                   "strict static remains CPU-only"):
                    assert diagnostic in output, (command, diagnostic, output)
            else:
                assert result.returncode == 0, (command, output)
            checks += 1
print(f"{checks} configure capability cases passed (OFF/EGL/strict CPU; Vulkan rejected)")

# Exercise each real entry point: a script-only check cannot detect a missing
# include, and rejection must precede optional graphics/engine discovery.
for source in (root, root / "tests/blender"):
    for strict in ("compatibility", "static"):
        if strict == "static" and not sys.platform.startswith("linux"):
            continue  # The native static profile itself is Linux-only.
        for blender in ("OFF", "ON"):
            with tempfile.TemporaryDirectory(prefix="freej-blender-audit-") as build:
                command = [cmake, "-S", str(source), "-B", build,
                           f"-DFREEJ_NATIVE_PROFILE={strict}",
                           f"-DFREEJ_STRICT_STATIC={'ON' if strict == 'static' else 'OFF'}",
                           f"-DFREEJ_WITH_BLENDER={blender}", "-DRAY_ENABLE_VK_IMPL=ON"]
                result = subprocess.run(command, capture_output=True, text=True)
                output = " ".join((result.stdout + result.stderr).split())
                assert result.returncode != 0 and "Ray Vulkan unavailable" in output, (command, output)
                checks += 1
print(f"{checks} total capability cases passed, including {checks - 8} actual configure rejections")
