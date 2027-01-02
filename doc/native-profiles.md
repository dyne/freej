# Native profiles

## Choose rendering independently of media and plugins

Existing shows keep their scripts and assets. The default is `--gpu off`.
The shipped automatic qualification table is empty: `--gpu auto` keeps CPU
rendering on untested hardware and rejects recognized software adapters.
There is no startup performance benchmark or customer telemetry.

| Path | Selection | Evidence and limits |
| --- | --- | --- |
| Existing CPU compositor | Default or `--gpu off` | No GPU device or swapchain creation by FreeJ. |
| SDL GPU compositor | `--gpu vulkan` on a compatible Linux native SDL output | Explicit opt-in; a missing loader/driver fails before playback. Unsupported operations can remain CPU work. |
| Automatic compositor | `--gpu auto` | Requires reviewed hardware benefit, matching attached device and eligible frozen features; no class currently qualifies. |
| Native Picture color/source/blur | `FREEJ_GPU_EFFECTS=ON` and explicit Vulkan | Enabled by default on shared glibc Linux builds. Plugins still execute on CPU. |
| Saved timeline export | CPU default or `freej --gpu=vulkan edit render` | Vulkan-enabled builds can composite eligible timelines before reading pictures back for encoding. |
| Strict static and WASM | CPU only | These profiles exclude the native GPU backend. |
| Video decode/encode and Blender | Independent capability controls | Vulkan composition does not imply VA-API, NVENC, Vulkan Video or a Blender GPU backend. See the media and Blender sections below. |

`freej --gpu off --gpu-info` reports selection without opening a show.
`freej --gpu vulkan --gpu-info` probes a device with a small validated draw,
then exits. Read `compiled`, `probed`, adapter and `reason`; probe readiness
does not prove that a show used GPU work. In a show, `picture_trace()` exposes
actual graph work and transfers. A GPU present without scene draws can still
be a CPU composite. See [measurements and eligibility](gpu-benchmarks.md).

For a local developer build, reuse a prepared GPU-enabled SDL SDK from the
Ubuntu recipe below; the compatibility SDK recipe disables SDL Vulkan.
With the required dependencies and effects fixture already prepared:

```bash
PKG_CONFIG_PATH="$SDL_SDK/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}" \
cmake -S . -B build-gpu -G Ninja \
  -DFREEJ_USE_SYSTEM_MOZJS=ON -DFREEJ_SYSTEM_MOZJS_PACKAGE=mozjs-115 \
  -DFREEJ_USE_SYSTEM_FFMPEG=ON -DFREEJ_SDL3_LINKAGE=STATIC \
  -DCMAKE_PREFIX_PATH="$SDL_SDK" -DFREEJ_GPU=ON -DFREEJ_GPU_VULKAN=ON \
  -DFREEJ_GPU_EFFECTS=ON -DFREEJ_FREI0R_BUNDLE="$EFFECTS_FIXTURE" \
  -DCMAKE_INSTALL_PREFIX=/usr -DCMAKE_INSTALL_LIBDIR=lib
cmake --build build-gpu --parallel
DESTDIR="$PWD/stage" cmake --install build-gpu
```

On Debian 13 use `mozjs-128`; that substitution does not verify Ubuntu or ARM64.
`FREEJ_GPU=OFF` excludes the backend. `AUTO` permits a CPU-only build if inputs
are missing; explicit `ON` rejects missing build prerequisites. GPU effects default
to ON for Windows and shared glibc Linux builds. They default to OFF for
musl. Strict static stays CPU-only. Pass `-DFREEJ_GPU_EFFECTS=OFF` to opt
out or `-UFREEJ_GPU_EFFECTS` to restore the default in an existing build.
SDL archive linkage does not remove its runtime
driver loading. System FFmpeg may itself depend on the Vulkan loader through
libplacebo: `--gpu off` cannot remove an ELF dependency of another library.
It needs no GPU adapter or ICD. Strict static retains its separate CPU closure.

Run the unchanged installed modern show, then the native-effect show from the
same JavaScript directory. Substitute the absolute staged executable; retain
the recipe's runtime library paths for a compatibility build:

```bash
stage=$(realpath stage/usr)
freej_bin="$stage/bin/freej"
export LD_LIBRARY_PATH="$stage/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
cd "$stage/share/doc/freej/scripts/javascript"
"$freej_bin" --gpu off -D 1 -c -s 80x60 -j examples/modern-show.js
"$freej_bin" --gpu vulkan -D 1 -c -s 80x60 -j examples/modern-show.js
"$freej_bin" --gpu vulkan -D 1 -c -s 80x60 -j examples/gpu-native-effects.js
```

The first show prints `Modern show rendered 24 frames`. The second script
prints `Native effects show:` and its trace. With effects enabled, eligible
native rendering has nonzero `gpuNodes` and zero `downloadBytes` for display.
Its trace also reports actual graph `draws`. Ordinary compositor counters can
show zero draws while presenting a resident Picture override; keep graph work
and ordinary presentation counters separate.
With effects disabled or CPU selected, it remains a working CPU show and
reports zero GPU nodes. Calling `sample()` requests CPU pixels and can cause
a download; validate those pixels in a separate pass. These finite startup
scripts call `quit()`, whose established successful script exit status is 1.
In the extracted static archive, run from `freej/examples` so the sibling
`lib` directory is available. Vulkan is unavailable there and explicit
selection exits 2:

```bash
cd freej/examples
../bin/freej --gpu off -D 1 -c -s 80x60 -j javascript/modern-show.js
../bin/freej --gpu off -D 1 -c -s 80x60 -j javascript/gpu-native-effects.js
```

For an unavailable-driver diagnostic, point `VK_DRIVER_FILES` and
`VK_ICD_FILENAMES` at an absent JSON file. Auto keeps CPU; explicit Vulkan
returns nonzero before playback. Force `--gpu off` to roll back on the next
launch; no script, project, preference or asset is rewritten. For wrong pixels,
retain the CPU comparison, device/driver, size, feature set and trace. For
stalls, check byte-budget/CPU fallback reasons and display downloads before
making a speed claim. Software Vulkan, Xvfb and a successful package smoke
prove functionality only; physical performance and scanout remain unknown.
Editor review options follow the project, for example
`freej edit play project.json --gpu auto` or
`freej edit preview project.json --screen --gpu vulkan`. Editor auto remains
CPU before adapter construction; it has no qualified class. The full editor
guide's "Renderer selection and exact output" section is in `doc/editor.md`
in source or `share/doc/freej/editor.md` in a regular installation. The static
archive carries it at `.agents/skills/freej/guide/editor.md`.

### Indexed delivery from an install

Run these commands from the installed JavaScript directory used above.
Use absolute paths to a fresh output directory and to the installed
executable. The example uses procedural Picture input and has no media
dependencies.

```sh
freej_bin=/absolute/path/to/install/bin/freej
out=/absolute/path/to/new-output-directory
mkdir -p "$out"
"$freej_bin" edit render --show examples/indexed-delivery.js --size 80 64 \
  --fps 30 --duration 1 --monitor off -o "$out/offscreen.mkv"
"$freej_bin" edit render --show examples/indexed-delivery.js --size 80 64 \
  --fps 30 --duration 1 --monitor live -o "$out/monitored.mkv"
```

The live commands above select CPU or Vulkan. Pick `--gpu off` to
recover from an unavailable Vulkan probe or to compare CPU pixels. The two
indexed commands use the CPU reference encoder. `--monitor off` delivers
recording alone, `--monitor render` adds a preview at render speed, and
`--monitor live` adds a paced preview. Both files contain the same 30
pictures and timestamps, including alpha in the FFV1 reference. Closing
the monitor leaves the indexed writer running. Decode both outputs to
`rgba` with the SDK FFmpeg and compare the byte streams. Use SDK FFprobe
to compare frame counts and timestamps at container precision.

Classic `--record-show` captures the CPU SDL viewport synchronously at
actual presentation times. For Vulkan playback and VA-API encoding,
use the separate [explicit recorder](#explicit-va-api-recording) after
checking codec and device availability. Physical encoder results are
outside the local software checks.

## Moving from FreeJ 1.x to 2.0

Build the Linux amd64 compatibility profile from source if a set uses external
frei0r modules. It searches the configured library directory,
`~/.freej/plugins`, and the system effect directories.
Keep your existing show scripts, assets, and modules together, and replay a
copy of the show with 2.0 before switching your performance setup.

Choose the Linux amd64 static build for sets that use the built-in frei0r
effects Brightness, Invert0r, and onecol0r. It loads those effects from its
own executable and does not scan plugin directories. It uses fonts, display
and audio services, and show assets supplied by your system. Launch shows
from the command line using `freej -j show.js`.

Both Linux profiles connect to the user’s running PipeWire daemon for
audio. The JavaScript `AudioJack(port, window, rate)` constructor keeps
its name for existing scripts. Set `port` to a PipeWire source shown by
`pw-link -o`, in `node.name:port.name` form. The FreeJ input and output
ports are visible in the PipeWire graph when in use and can be patched
with `pw-link` or a graph manager. The compatibility build uses
`libpipewire-0.3`. The static build includes the native client transport
and connects over the daemon’s Unix socket. Both use the normal PipeWire
runtime directory and remote, overridable with `PIPEWIRE_RUNTIME_DIR`
and `PIPEWIRE_REMOTE`.

Keep the 1.x installation and runtime libraries in a separate prefix from
2.0. If a third-party effect or a show fails in 2.0 compatibility, launch
the saved 1.x executable by its full path, restore its original library and
plugin environment, and open the saved 1.x copy of the show. Keep the 2.0
prefix separate while investigating the difference.

### Check a staged package

Build and stage each profile using the [Linux CI recipes](native-ci.md).
GitHub provides the source archives for each release tag. The static musl
release packages are `freej-linux-amd64-static.tar.gz`,
`freej-linux-arm64-static.tar.gz` and `freej-linux-riscv64-static.tar.gz`.
Choose the archive for your CPU. Each extracts into
`freej/`, with its release number in `freej/VERSION`, the executable at
`freej/bin/freej`, and the JavaScript and interview examples under
`freej/examples/`.

```bash
tar -xzf freej-linux-amd64-static.tar.gz
./freej/bin/freej -v
```

In the corresponding build environment, set `stage` to the staged prefix.
For compatibility, retain the loader path for the build recipe's runtime
libraries. Confirm the version and selected profile before running a set:

```bash
LD_LIBRARY_PATH="$stage/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" "$stage/bin/freej" -v
PKG_CONFIG_PATH= PKG_CONFIG_LIBDIR="$stage/lib/pkgconfig" pkg-config --modversion freej
PKG_CONFIG_PATH= PKG_CONFIG_LIBDIR="$stage/lib/pkgconfig" pkg-config --variable=profile freej
```

The CLI and pkg-config should report the release version. The pkg-config
profile is `compatibility` for a local shared build and `static` for the
staged static SDK. Use the external-effect show
replay for compatibility and the installed static stage check below for
the built-in effects.

### Native SDK transition

The shared package uses the SONAME `libfreej.so.2`. Beat tracking changed
the layouts of `AudioCollector` and the script contexts. Rebuild C++ clients
against the ABI 2 headers and relink them. Keep binaries linked to
`libfreej.so.1` or `libfreej.so.0` with their matching libraries and SDKs.
Rebuild consumers of the static archive too.
The installed `freej.h` and `freej_plugin.h` C headers and the frei0r
plugin interface retain their existing definitions.

Use C++20 with the system C++ runtime from Debian 13 amd64. The tested
compiler is GCC/G++ 12.4.0 from the native SDK. The installed `freej.pc`
includes the pinned JSAPI headers and `XP_UNIX`, exposes the ABI generation
as `abi_version` (currently `2`), and reports the engine release as
`spidermonkey_version`.
Use the native dependency development SDKs from the corresponding profile
when compiling against FreeJ. The staged static SDK supplies its link archives
and emits the full grouped link with both `pkg-config --cflags --libs freej`
and `pkg-config --static --cflags --libs freej`.

Native JSAPI clients use `JsParser::with_owner` for direct access to
SpiderMonkey and manage their roots within that callback. The embedding
notes describe the ownership rules and synchronous entry points.
[SpiderMonkey embedding guide](spidermonkey-port.md)

## Build selections

CMake defaults to `-DFREEJ_NATIVE_PROFILE=compatibility`. This profile
uses the established system and workspace SDK libraries and searches the
existing effect directories for frei0r.

`FREEJ_FREI0R_BACKEND` selects `AUTO`, `BUNDLE`, or `DIRECTORY`. `AUTO`
uses `BUNDLE` for the static profile and `DIRECTORY` for compatibility.
Compatibility builds can also choose `BUNDLE` with `FREEJ_FREI0R_BUNDLE`
pointing to the bundle prefix. That selection compiles out frei0r directory
scanning and module loading and reports the built-in provider IDs. The
static profile rejects `DIRECTORY`. Configure output and the installed
`freej.pc` field `frei0r_backend` report the resolved provider.

`-DFREEJ_NATIVE_PROFILE=static` selects the Linux archive build. It links
the engine and CLI with their selected static libraries.
The frei0r bundle registers the built-in effects Brightness, Invert0r, and
onecol0r at startup. Both profiles use the same frei0r instance host and keep
the effect names used in shows.

Configure prints the enabled selections and exports them through the installed
`freej.pc`. The engine reports the same selections at startup.
These are build selections. The historical movie factory and other runtime
limitations are recorded in the [capability ledger](capabilities.md).

## System SpiderMonkey and Ubuntu 24.04

Install your distribution's SpiderMonkey development package and configure
the compatibility build in a fresh directory.

```bash
cmake -S . -B build-system -G Ninja -DFREEJ_USE_SYSTEM_MOZJS=ON
cmake --build build-system --parallel
```

`FREEJ_USE_SYSTEM_MOZJS` defaults to `OFF`, which selects the pinned
SpiderMonkey build. With the option enabled, FreeJ looks for the versioned
`mozjs-140`, `mozjs-128`, and `mozjs-115` pkg-config modules in that order.
Set `-DFREEJ_SYSTEM_MOZJS_PACKAGE=mozjs-115` to select Ubuntu 24.04's
`libmozjs-115-dev` explicitly. The installed FreeJ SDK uses the selected
development package for JavaScript headers and linking.

The Ubuntu 24.04 amd64 and arm64 release packages link against Ubuntu's
SpiderMonkey, FFmpeg, FFTW, PipeWire, OpenGL and other system libraries. They
use the directory backend for frei0r plugins. Install the package for your
architecture with APT so it can resolve the runtime dependencies.

```bash
sudo apt install "./freej-ubuntu-24.04-$(dpkg --print-architecture)-dynamic.deb"
```

For a source build on Ubuntu 24.04, install the development packages listed
in [the Ubuntu workflow](../.github/workflows/ubuntu-dynamic.yml). Build the
pinned SDL3 fallback and point CMake at its pkg-config files and CMake
packages.

```bash
work=$(mktemp -d)
tests/sdl-linux-sdk.sh ubuntu "$work/sdl"
PKG_CONFIG_PATH="$work/sdl/sdk/lib/pkgconfig${PKG_CONFIG_PATH:+:$PKG_CONFIG_PATH}" \
  cmake -S . -B build-ubuntu -G Ninja \
    -DFREEJ_USE_SYSTEM_MOZJS=ON -DFREEJ_SYSTEM_MOZJS_PACKAGE=mozjs-115 \
    -DFREEJ_USE_SYSTEM_FFMPEG=ON -DFREEJ_SDL3_LINKAGE=STATIC \
    -DCMAKE_PREFIX_PATH="$work/sdl/sdk" -DFREEJ_WITH_OPENGL=ON
cmake --build build-ubuntu --parallel
```

`FREEJ_USE_SYSTEM_FFMPEG=ON` accepts the FFmpeg 6.1 development libraries
provided by Ubuntu 24.04. It defaults to `OFF` for builds targeting the pinned
FFmpeg SDK.

`FREEJ_SDL3_LINKAGE=SHARED` selects compatible shared SDL3, SDL3_image
and SDL3_ttf from pkg-config. The required versions are 3.4.20, 3.4.8 and
3.2.2, respectively. `AUTO` keeps the standard pkg-config selection.
`STATIC` uses installed SDL archive targets, as the Ubuntu release does
because Ubuntu 24.04 lacks SDL3 at these versions.

The Ubuntu SDL archives retain runtime loading for Wayland, KMS/DRM,
PipeWire, OpenGL and the Vulkan loader. `-S sdlgl` selects the separate
experimental OpenGL viewport. The default compositor stays on CPU;
`--gpu vulkan` opts into the SDL GPU path on a native SDL output.
The installed-package test compares real software-Vulkan draws and CPU pixels.

## Build for this Debian machine

Use the compatibility profile with Debian's glibc and shared libraries.
This recipe builds FreeJ's C and C++ code with GCC's `-O3`,
`-march=native`, `-mtune=native`, and link-time optimization, with the
x86-64 SIMD paths enabled. Build on the machine that will run it. The
result can use instructions unavailable on other CPUs. Libraries from
Debian retain their package build options.

On Debian 13 amd64, install the compiler and shared development packages.
Debian's FFmpeg 7.1 packages supply `libavfilter-dev` and the other media
libraries for this build.

```bash
sudo apt update
sudo apt install build-essential cmake ninja-build ccache pkg-config python3 git \
    libavcodec-dev libavformat-dev libavutil-dev libswscale-dev \
    libswresample-dev libavfilter-dev libpipewire-0.3-dev \
    libogg-dev libvorbis-dev libtheora-dev libfftw3-dev \
    libsamplerate0-dev liblo-dev libshout-dev \
    libfreetype-dev libfontconfig-dev libcairo2-dev libasound2-dev \
    libx11-dev libxss-dev
```

For optional screenshots, ASCII output, or Wii remote input, add
`libgd-dev`, `libaa1-dev`, or `libcwiid-dev libbluetooth-dev`, respectively.

Debian 13's SDL3 and SDL3_image packages are older than FreeJ's minimums
of 3.4.20 and 3.4.8. Use the shared SDL SDK from FreeJ's lock file and the
pinned standalone SpiderMonkey build. FreeJ checks the exact SpiderMonkey
source revision as well as the version. If you have those builds already,
set `sdl_sdk` to the SDL install prefix and `mozjs_obj` to the SpiderMonkey
object directory. Both paths should remain available when you build.

To prepare them from the checkout, install the SDK build prerequisites and
use a persistent directory without spaces. The compiler extracted by the
legacy helper is used to bootstrap SpiderMonkey. FreeJ itself uses Debian's
system GCC and G++.

```bash
sudo apt install curl xz-utils patch m4 llvm zlib1g-dev \
    libxext-dev libxrender-dev libxrandr-dev libxcursor-dev libxi-dev \
    libxinerama-dev libxfixes-dev libxkbcommon-dev libgl-dev libegl-dev \
    libpng-dev libjpeg-dev libtiff-dev libwebp-dev

sdk_dir="$HOME/.local/opt/freej-native-sdk"
mkdir -p "$sdk_dir"
python3 tests/legacy-linux-sdk.py "$sdk_dir/compiler" --skip-historical-media
tests/mozjs-linux-sdk.sh "$sdk_dir/mozjs" "$sdk_dir/compiler/gcc12"
CC=gcc CXX=g++ tests/sdl-linux-sdk.sh compatibility "$sdk_dir/sdl"
mozjs_obj="$sdk_dir/mozjs/obj"
sdl_sdk="$sdk_dir/sdl/sdk"
```

From the source checkout, keep `sdl_sdk` and `mozjs_obj` set as above.
Select that SDL prefix and let pkg-config resolve the other libraries from
Debian. Use a fresh build directory and a separate install prefix for the
tuned executable.

```bash
unset CPPFLAGS CFLAGS CXXFLAGS LDFLAGS LD_LIBRARY_PATH PKG_CONFIG_LIBDIR PKG_CONFIG_SYSROOT_DIR
export PKG_CONFIG_PATH="$sdl_sdk/lib/pkgconfig"
pkg-config --print-errors --exists \
    'sdl3 >= 3.4.20' 'sdl3-image >= 3.4.8' 'sdl3-ttf >= 3.2.2' \
    'libavfilter >= 10.5.100' 'libpipewire-0.3 >= 0.3.65'

build="$PWD/build-native-shared"
prefix="$HOME/.local/opt/freej-native"
opt_flags='-O3 -DNDEBUG -march=native -mtune=native'
cmake -S . -B "$build" -G Ninja \
    -DCMAKE_C_COMPILER=gcc -DCMAKE_CXX_COMPILER=g++ \
    -DCMAKE_BUILD_TYPE=Release \
    "-DCMAKE_C_FLAGS_RELEASE=$opt_flags" "-DCMAKE_CXX_FLAGS_RELEASE=$opt_flags" \
    -DCMAKE_INTERPROCEDURAL_OPTIMIZATION=ON -DFREEJ_WITH_CPU_ACCEL=ON \
    -DFREEJ_NATIVE_PROFILE=compatibility "-DFREEJ_MOZJS_OBJDIR=$mozjs_obj" \
    -DCMAKE_INSTALL_LIBDIR=lib -DCMAKE_INSTALL_RPATH_USE_LINK_PATH=ON \
    "-DCMAKE_INSTALL_PREFIX=$prefix"
cmake --build "$build" --parallel "$(nproc)"
ctest --test-dir "$build" --output-on-failure --no-tests=error \
    -R '^(freej-script-scene|frame-step-test)$'
cmake --install "$build"
```

The install includes `libfreej.so.2` and the pinned SpiderMonkey shared
library. Its loader path includes the local SDL SDK. Keep the SDL prefix
in place while using this install. Check the dependencies on the installed
engine, where FFmpeg and PipeWire are linked:

```bash
"$prefix/bin/freej" -v
ldd "$prefix/lib/libfreej.so.2"
readelf -d "$prefix/lib/libfreej.so.2" | grep -E 'SONAME|NEEDED|RUNPATH'
```

The FFmpeg and PipeWire entries should resolve to Debian's system library
directory, and the SDL entries to the shared SDL prefix. All entries
should resolve to a file.

## Build the SDKs

Use Debian 13 amd64 and a scratch path without spaces. The compiler, development
tools and compatibility packages are listed in the [reference build](legacy-reference.md).
The pinned source versions, archive dependencies and licenses are in the
[dependency map](native-dependencies.md).

```bash
work=$(mktemp -d)
legacy=$work/reference
archives=$work/archives
native=$work/native
python3 tests/legacy-linux-sdk.py "$legacy" --skip-historical-media
tests/movie-linux-sdk.sh compatibility "$work/movie-compat"
tests/movie-linux-sdk.sh static "$work/movie-static"
python3 tests/native-linux-archives.py "$archives" --reference-sdk "$legacy" --skip-sdl12
python3 tests/native-static-sdk.py "$native" --archive-sdk "$archives" --reference-sdk "$legacy"
gcc="$legacy/gcc12/usr/bin/gcc-12"
gxx="$legacy/gcc12/usr/bin/g++-12"
tests/mozjs-linux-sdk.sh "$work/mozjs" "$legacy/gcc12"
CC="$gcc" CXX="$gxx" tests/pipewire-linux-sdk.sh "$work/pipewire"
CC="$gcc" CXX="$gxx" tests/sdl-linux-sdk.sh compatibility "$work/sdl-compat"
archive_usr="$archives/debian/usr"
extensions_usr="$native/packages/usr"
PKG_CONFIG_PATH="$archive_usr/lib/x86_64-linux-gnu/pkgconfig:$extensions_usr/lib/x86_64-linux-gnu/pkgconfig" \
    CC="$gcc" CXX="$gxx" tests/sdl-linux-sdk.sh static "$work/sdl-static" "$archive_usr" "$extensions_usr"
read -r _ frei0r_url < <(tail -n 1 tests/native-ci.lock)
curl -fL "$frei0r_url" -o "$work/frei0r.tar.gz"
tests/frei0r-linux-sdk.sh "$work/frei0r.tar.gz" "$work/effects"
```

Both profiles use the standalone engine from Firefox Release 161.0.1. The
engine recipe verifies the Firefox, Rust 1.95.0 and cbindgen 0.29.4 archives
against the lock before extraction. It builds with GCC 12.4.0, GNU Make,
Python 3, m4, LLVM objdump and zlib development headers. Set
`FREEJ_MOZJS_DOWNLOAD_CACHE` to a directory of existing input archives to
reuse them by checksum. The build uses ccache when available.

The compatibility package installs `libmozjs-161.so` beside
`libfreej.so.2`. FreeJ uses relative loader paths within the package
and the compatibility profile's external SDL, PipeWire and other runtime
libraries from the SDK or system. The static package includes the engine, Rust and pure-virtual
support archives with the profile's link group. The Mozilla license texts,
source lock and patch ship under `share/doc/freej/spidermonkey`.
[Engine lock](../tests/mozjs-probe/engine.lock)

Both profiles use [FFmpeg 7.1.5](https://ffmpeg.org/releases/ffmpeg-7.1.5.tar.xz)
for movie decoding. The [movie SDK lock](../tests/movie-linux-sdk.lock)
pins the release source and the recipe builds the decoder and native
demuxer libraries, plus FFV1/float32 PCM encoders and Matroska muxing for
[headless reference extraction](editor.md). Both profiles include libavfilter's
channel-linked audio limiter and sample converter. The SDK builds libraries only.
The compatibility recipe also builds WebM muxing and links pinned
libvpx 1.17.0 and libopus 1.6.1 into libavcodec using the
[WebM SDK lock](../tests/webm-linux-sdk.lock). It stages the six FFmpeg
runtime libraries beside libfreej along with the source locks and notices
under `share/doc/freej/movie-runtime/`. Preset availability follows the
encoders in the selected SDK. The static package supports reference
delivery, and it offers FFV1/FLAC when its SDK includes the FLAC encoder.
Use `freej edit capabilities --json` to check a running installation.
The packages install the [interview recipe and fixtures](editor-demo/README.md)
under `share/doc/freej/editor/demo/`. Compatibility stages the pinned
Brightness module there. Static uses its built-in Brightness effect.
The historical FFmpeg 0.8.15 SDK remains available for
reproducing the reference observations.

Both Linux profiles use SDL 3.4.20, SDL3_image 3.4.8 and SDL3_ttf 3.2.2
from the [SDL SDK lock](../tests/sdl-linux-sdk.lock). The compatibility
profile uses shared SDL3 libraries. The static profile links the SDL3
archives and the X11 extensions from the
[static SDK lock](../tests/native-static-sdk.lock). The static SDL3 build
disables the dynamic API and shared X11 loading. The archived Xlib also
builds with loadable cursor and locale modules disabled. FreeJ uses X11 or the
dummy display driver and polls SDL3 for input. Both profiles build against the PipeWire 1.4.2 source from the
[PipeWire SDK lock](../tests/pipewire-linux-sdk.lock). The recipe also builds
the daemon used by the private software test graph.

The SDK retains source licenses, Debian package copyright files, lock inputs
and build trees in its working directory.

The static configure step validates the archive paths and verifies a
static link using SDL3, SDL3_image, SDL3_ttf, FFmpeg, frei0r, PipeWire and
samplerate. It requires the built-in PipeWire native transport and SPA
support archive from the pinned SDK. Explicit shared-object loading fails in the static application.
Supported optional selections such as AAlib and CWiid require their corresponding
archives. OpenGL, libunicap and OpenCV still have compatibility paths and
need verified archive closures before the static profile can select them.

## Build and install with assertions disabled

Use the same SDK inputs for both builds. The following commands use Bash.
`tests/freej-build-test.sh` prints the installed prefix and separate DESTDIR
stage for each run and retains its build and test logs.

```bash
debian=$legacy/debian/usr
debian_lib=$debian/lib/x86_64-linux-gnu
export CC="$legacy/gcc12/usr/bin/gcc-12"
export CXX="$legacy/gcc12/usr/bin/g++-12"
export CFLAGS="-O2 -DNDEBUG" CXXFLAGS="-O2 -DNDEBUG"
export CPPFLAGS="-I$debian/include" LDFLAGS="-L$debian_lib"
export FREEJ_MOZJS_OBJDIR="$work/mozjs/obj"
export PKG_CONFIG_PATH="$work/sdl-compat/sdk/lib/pkgconfig:$work/movie-compat/sdk/lib/pkgconfig:$work/pipewire/sdk/lib/pkgconfig:$debian_lib/pkgconfig"
export LD_LIBRARY_PATH="$work/sdl-compat/sdk/lib:$work/movie-compat/sdk/lib:$work/pipewire/sdk/lib:$debian_lib"
tests/freej-build-test.sh -DFREEJ_NATIVE_PROFILE=compatibility

archive_usr=$archives/debian/usr
export CPPFLAGS="$CPPFLAGS -I$archive_usr/include"
export PKG_CONFIG_PATH="$work/sdl-static/sdk/lib/pkgconfig:$work/movie-static/sdk/lib/pkgconfig:$work/pipewire/sdk/lib/pkgconfig:$debian_lib/pkgconfig:$archive_usr/lib/x86_64-linux-gnu/pkgconfig:$archive_usr/share/pkgconfig:$extensions_usr/lib/x86_64-linux-gnu/pkgconfig"
for modules in "$archives"/prefixes/*/lib/pkgconfig; do
    PKG_CONFIG_PATH="$PKG_CONFIG_PATH:$modules"
done
mkdir "$work/no-host-pkgconfig"
PKG_CONFIG_LIBDIR="$work/no-host-pkgconfig" \
    tests/freej-build-test.sh -DFREEJ_NATIVE_PROFILE=static \
        -DFREEJ_NATIVE_SDK="$native" -DFREEJ_FREI0R_BUNDLE="$work/effects"
```

Set `compat_prefix` and `static_prefix` to the respective installed prefixes.
For compatibility startup, include `$compat_prefix/lib` in
`LD_LIBRARY_PATH`. Use the external-effect [show replay](../tests/show-replay/README.md)
on that build. Retain the normal list of directories and its external
effect modules.

## Check the installed static stage

Run `tests/native-ci-run.sh static PREPARED_WORK NEW_EVIDENCE_DIR` with
the pinned SDKs prepared by `tests/native-ci-prepare.sh`. It builds the
factory consumer with the installed package flags and checks the CLI and
factory with Xvfb and a private PipeWire daemon. Linux Landlock limits
the staged processes to runtime resources and `strace` audits file
accesses. The checks verify image and built-in effect rendering, capture
from the native PipeWire graph, and absence of external library and
effect lookups.

The CLI linker map is `src/freej.map` in the build directory. The
evidence also includes the installed-consumer linker map,
`readelf` output and file traces. Physical MIDI, joystick, capture and
audio devices need their respective rigs. glibc’s NSS configuration and
any external ALSA or OpenSSL providers remain runtime inputs.

## Explicit VA-API recording

Linux compatibility builds with SDL Vulkan and FFmpeg's `h264_vaapi` encoder
can record a finite show to Matroska:

```sh
freej --gpu vulkan -s 1280x720 -f 25 \
  --record-vaapi capture.mkv --record-frames 250 \
  --record-device /dev/dri/renderD128 -j show.js
```

This command requires an `on_show_frame` show or a supported local picture
source. It uses the existing finite show clock, including `set_show_soundtrack`
PCM, and presents the GPU canvas while recording it. Independently paced live
sources, legacy scripts that call `cafudda`, Processing, multiple viewports,
pause, and interactive script controllers are unavailable in this mode. Native
quit/Escape and Ctrl-F remain responsive during encoder pressure. Use ordinary
live playback for interactive shows. Frame count and cadence are explicit;
there are no dropped file frames or implicit encoder changes.

The initial adapter accepts even dimensions up to 4096 with a 32-MiB packed
image budget, integer CLI cadence 1–1000, and mono/stereo 8–192-kHz soundtrack
PCM. The private sink also preserves rational frame intervals; intervals that
collapse on Matroska's actual millisecond clock are rejected. RGB code values
are interpreted as SDR BT.709, converted to limited-range NV12, and uploaded
through FFmpeg's own VA-API device. Alpha is discarded for opaque H.264 output.
The SDL public API does not provide a qualified shared-image/fence contract;
this is an explicit fenced download/conversion/upload path. Completion reports
actual download bytes, staged RGB and uploaded NV12 bytes, and observed timings.
Measure those costs on the intended hardware before choosing this path.

Encoder/device qualification precedes script evaluation and output creation.
The full format/audio preflight precedes opening a sibling temporary file.
Only a completely drained recording with unchanged inputs is atomically
published; cancellation and errors preserve an existing destination. Source
aliases, symlinks, directories and incompatible containers are rejected.
No encoder or output is created by default. Strict static, WASM and other
unsupported profiles fail an explicit recording request. A compatibility build
whose FFmpeg omits VA-API also returns an actionable error. The pinned portable
movie SDK may omit this hardware encoder. CPU reference/FFV1/VP9 exports,
streaming, and delivery presets retain their existing defaults.

Tests use real software codecs through the production recording adapter and
the native GPU compositor. These tests establish sequencing, colors, sync,
drain and rollback; they do not establish VA-API hardware support or throughput.
Physical qualification additionally requires a successful H.264 encode and an
independent ffprobe/ffmpeg decode on the actual device.
