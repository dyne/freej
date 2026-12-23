# Isolated SDL GPU platform qualification

This target uses the actual production placement shaders and
`src/gpu/placement_pipeline.h`, also called by `PlacementRenderer`. It links
only SDL3 and the private shader registries. It needs no FreeJ engine,
FFmpeg, SpiderMonkey, frei0r, audio or installed package. Python verifies
the portable manifest and emits embedded native assets; shader compilers
are needed only to regenerate those checked-in assets.

The probe makes a forced SDL device, uploads a labeled 17×9 corner tile
with an alpha ramp, and renders into a 21×13 RGBA8 target. Three separate
cases check channel order/upper-left origin, source-alpha arithmetic and
negative-origin crop/scissor. Each has one draw and explicit readback.
Independent C++ and Python scalar oracles require exact bytes, retaining
expected and actual frames, maximum error and first mismatch coordinates.
Pixel mutations prove the comparisons reject channel, origin and crop
errors. Missing stages and bad resource counts fail before device creation.
The platform table also rejects implicit/unknown drivers and foreign,
truncated or mismatched immutable shader entries.

## Native Metal fixture on an existing Mac development host

Use an already prepared SDL 3.4.20 or newer with its Metal GPU driver,
a native C++20 compiler, CMake 3.24+, pkg-config and Python 3.10+.
Select the SDL prefix already qualified for that host, without replacing
system libraries or building a FreeJ application port:

```sh
export PKG_CONFIG_PATH=/existing/SDL3/prefix/lib/pkgconfig
cmake -S tests/gpu/platform-fixture -B build-platform-metal -DFREEJ_PLATFORM_FIXTURE_DRIVER=metal -DFREEJ_PLATFORM_FIXTURE_REQUIRE_DRIVER=ON
cmake --build build-platform-metal --parallel 2
ctest --test-dir build-platform-metal --no-tests=error --output-on-failure --output-junit "$PWD/build-platform-metal/metal.xml"
```

Do not set Linux's `SDL_VIDEODRIVER=offscreen` or Vulkan ICD overrides on
a Mac. The executable runs SDL on its main thread and supplies the MSL
entry point `main0` with SDL's buffer0/texture0,1/sampler0,1 conventions.
SDL compiles the embedded MSL at runtime. No metallib or `xcrun metal`
step is required for this source variant. MSL is classified as source in
the manifest until that actual Metal compile and draw succeeds.

Direct commands retain the same raw comparison receipts:

```sh
build-platform-metal/gpu-platform-fixture --selection-test
build-platform-metal/gpu-platform-fixture metal corner metal-results
build-platform-metal/gpu-platform-fixture metal alpha metal-results
build-platform-metal/gpu-platform-fixture metal crop metal-results
```

Exit 77 means the explicit driver/video subsystem is unavailable, with
`draws=0`; it never becomes a CPU or other-driver success. Exit 2 identifies
invalid input, shader-interface or pipeline errors. A pixel mismatch returns
1 and retains both frames. Successful output names the selected driver,
device and driver properties, with one draw and zero mismatches.

The required-driver option above turns absence into a failed qualification.
Other optional builds can mark an initially absent driver skipped; that is not
qualification. Shader negatives still run first on every host; absence after
any successful draw always fails. Require all three cases executed, all raw
pairs exact, the selection and input-regression cases passed, and an actual Metal
driver receipt before calling the fixture qualified. The results directory
uses unique runs; `latest.json` names the capture, `checks.json` records exact
commands/exits/times, and `artifacts.json` hashes the raw evidence.

## Debian software Vulkan evidence and scope

The same isolated target and production pipeline pass all three comparisons
on Debian 13 using SDL 3.4.20 and Mesa llvmpipe with an explicitly selected
software Vulkan ICD. The negative Metal request fails with no draw.
This validates shared pipeline behavior and fail-closed selection; it is
neither Metal execution nor hardware acceleration. Vulkan-only production
builds retain their existing shader embedding and need no native compiler.
The native variants are compiled into this fixture alone and never enable
the production application's `--gpu` choices.

| Qualification | Current status |
| --- | --- |
| Portable manifest, bindings, named layout and selection | Checked on Debian |
| Isolated SDL Vulkan draws | Three exact software-driver cases |
| MSL source generation | Reproducible, manifest verified |
| Native Metal compile/draw | Unavailable: no macOS host |
| FreeJ macOS application build | Unverified: native host and prepared application dependencies unavailable |
| Installed macOS package | Unavailable; no package built or installed |

The full application's Darwin branch is not evidence that it builds with the
required Apple SDL/media/JS dependencies. This Debian host has no Xcode or
macOS SDK: `xcrun --sdk macosx --show-sdk-path` fails because `xcrun` is absent.
The current full compatibility CMake graph also requires
`libpipewire-0.3>=0.3.65`, the selected FFmpeg SDK and SpiderMonkey (a prepared
stage or the explicitly selected system package), as well as its other native
dependencies. Those are application prerequisites, absent from this isolated
target; their availability on a Mac has not been established here.
On an authorized Mac with those
dependencies already prepared, record a separate compatibility configure,
build, complete CTest and staged install using `doc/native-profiles.md`.
Do not infer that application result from this SDL-only target. Stop for scope
review if the application requires a general platform port or unsupported
compiler; do not extend this fixture into one.

The resource conventions are documented by SDL's
[SDL_CreateGPUShader contract](https://wiki.libsdl.org/SDL3/SDL_CreateGPUShader).
The reviewed formats and regeneration toolchain are in
`tools/gpu/portable-toolchain.json` and `src/gpu/shaders/portable.json`.
