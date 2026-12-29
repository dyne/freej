# Windows native playback

## Find FreeJ from any project

Setup installs the `freej` skill in `%USERPROFILE%\.agents\skills\freej`.
Agents that scan this directory can use it after refreshing their skills.
The current-user default is `%LOCALAPPDATA%\Programs\FreeJ\bin\freej.exe`.
Setup records the actual executable path in the current user's registry,
including when you choose a custom directory. Read it in PowerShell.

```powershell
$freej = Get-ItemPropertyValue -LiteralPath 'HKCU:\Software\Dyne\FreeJ' -Name Executable
& $freej --help
& $freej '.\base.mkv' '.\overlay.png'
& $freej -j '.\show.js'
```

For the portable ZIP, set `$freej` to `bin\freej.exe` inside the extracted
FreeJ folder, for example `C:\Apps\FreeJ\bin\freej.exe`.
FreeJ writes help to PowerShell stdout and opens an SDL window for live
playback. Use [JavaScript shows](#run-a-javascript-show) for composition and
[headless rendering](#render-a-javascript-show) for video export.

## GPU selection boundary

The supported `windows-lite` application uses the existing CPU SDL surface
presenter. Offline DXIL/SPIR-V assets do not enable a driver in this profile.
`--gpu=off` and `--gpu=auto` preserve CPU playback and scripted shows;
`--gpu-info` reports `compiled=none`, `used=cpu`, and an unverified draw.
Explicit `--gpu=vulkan`, `--gpu=direct3d12` or `--gpu=metal` returns status 2
before opening media. GPU and live-pacing selector syntax errors return 2.
Other Windows CLI errors retain status 1. No GPU vendor DLL or shader compiler is needed for
the CPU package. Existing SDL/media capability limits remain in force.

The portable parser runs in both native suites. CMake profile selection controls
additionally run on non-Windows test hosts.
The Windows production suite covers direct PowerShell help, plotted artwork,
show export, and GPU selection. Both Setup and ZIP
smoke paths invoke the actual packaged executable, require the diagnostics
above, reject ignored forced-driver options, and compare default/off/auto
captures at matched decoded source timestamps. Their checksum-locked media
fixtures are silent: zero sample rate/channels and empty PCM are required.
`windows-playback` separately checks nonempty primary PCM against its tone
oracle with both off and auto. Raw captures and `gpu-results.json` are retained
by the existing Windows runtime evidence artifact.

On an already prepared, authorized native Windows build, run:

```powershell
cmake --build BUILD --parallel 4
$build = (Resolve-Path BUILD).Path
ctest --test-dir $build --no-tests=error --output-on-failure --output-junit "$build/windows-engine.xml"
$env:FREEJ_WINDOWS_FREI0R_RELEASE = 'C:\Downloads\frei0r-VERSION_win64.zip'
cmake --build BUILD --target windows-portable-zip
python tests/windows/portable-smoke.py prepare-fixtures --output FIXTURES
python tests/windows/portable-smoke.py test --archive ARCHIVE.zip --fixtures FIXTURES --scratch ZIP-RESULTS --expected-sha256 PRODUCER_SHA256
New-Item -ItemType Directory -Path INSTALL-RESULTS
python tests/windows/portable-smoke.py test-installed --freej INSTALLED/bin/freej.exe --fixtures FIXTURES --logs INSTALL-RESULTS
```

The existing Windows workflow supplies its pinned toolchain and verified
engine stages and runs both archive and Setup paths. A Linux wide-argument
harness can exercise the actual playback and show sources; it proves neither
Windows ABI/package support nor a GPU driver. A Linux configure of
`-DFREEJ_NATIVE_PROFILE=windows-lite` deliberately fails with
`requires a native Windows toolchain`. No Windows host or native GPU draw was
available for this milestone. Native Direct3D12/Vulkan remain unavailable
until a Windows driver fixture and application pipeline have real draw receipts.

The outstanding physical desktop matrix is explicit:

| Window | Windows scale | CPU/native paired capture | Text |
| --- | --- | --- | --- |
| 800×600 | 100% | Unavailable; Windows GPU presenter unqualified | Desktop text capture pending |
| 800×600 | 150% | Unavailable; Windows GPU presenter unqualified | Desktop text capture pending |
| 1280×720 | 100% | Unavailable; Windows GPU presenter unqualified | Desktop text capture pending |
| 1280×720 | 150% | Unavailable; Windows GPU presenter unqualified | Desktop text capture pending |

For future qualification, use the same corner tile, alpha ramp and crop
fixtures as the Vulkan suite; record actual driver/device identity, nonzero
draws and presents, and compare pre-display pixels before pairing desktop
captures at each size/scale. The current CPU smoke cannot substitute for that
matrix. Enabling the full compositor here requires a separately reviewed
application integration, beyond the reduced profile boundary.

The `windows-lite` CMake profile uses the qualified UCRT64 media SDK,
pinned SpiderMonkey stage and a static frei0r bundle. Build the stages with
`tests/windows/build-engine-stages.ps1`; it records source identities,
archive hashes and the generated plugin inventory.

The Windows bundle contains 163 registrations: 103 filters, 12 sources,
47 two-input mixers and one three-input mixer. `plugins.json` records each
registration ID, display name, color model and parameter descriptor.
`manifest.json` identifies the bundle; `omissions.json` explains every
excluded plugin. These configure-time facts are embedded in FreeJ rather
than read from an external plugin directory.

The following optional dependency groups are disabled in this bundle:

| Dependency | Omitted registrations | Cause |
| --- | --- | --- |
| Cairo | cairoimagegrid, cairogradient, mirr0r, shake0scillate, cairoaffineblend, cairoblend | `WITHOUT_CAIRO=ON` |
| gavl | rgbparade, scale0tilt, vectorscope | `WITHOUT_GAVL=ON` |
| OpenCV | facebl0r, facedetect | `WITHOUT_OPENCV=ON` |
| OpenGL | shadert0y | `WITHOUT_OPENGL=ON` |

The producer applies `tests/windows/frei0r-init.patch` to the locked source.
It changes three unconditional no-op initializers (`autothresh0ld`,
`colorenhance`, `pixs0r`) from zero to one to match FreeJ's existing
nonzero success convention. It changes no processing callbacks. The
staged provenance records the applied patch and its SHA256. Actual
initialization failures remain registration errors.

One-layer filter attachment accepts filter registrations only. Sources
and two/three-input mixers have descriptors in the inventory but require
their respective hosts and report an explicit unsupported-kind error on
unary attachment. Unknown IDs report an unknown-registration error.
Filters receive packed straight-alpha BGRA frames through the existing
`FilterInstance` host; RGBA plugins receive explicit channel conversion.
Effects run before placement, source alpha and layer opacity. Filtered
input dimensions must be multiples of eight between 8 and 2048 inclusive;
unsupported geometry reports an error rather than omitting an effect.

`ctest --test-dir BUILD -R '^windows-bundle$' --output-on-failure`
compares all descriptors with the staged inventory, exercises instance
lifetimes and errors, and checks exact captured executable pixels with
external plugin paths empty. It includes two brightness values, a
chromatic RGBA canary and filter-before-opacity composition checks.

## Load frei0r DLLs

Setup and the portable ZIP put the Windows frei0r release in the `frei0r-1` directory
beside `freej.exe`. FreeJ searches that directory automatically. To use an additional
build, extract its Windows x64 ZIP and set `FREI0R_PATH` in the PowerShell session that
launches FreeJ. The configured directories take precedence over the installed DLLs.

```powershell
$env:FREI0R_PATH = 'C:\Plugins\frei0r-win64'
& $freej --frei0r-info
& $freej -j '.\show.js'
```

Use absolute directory paths, separated by semicolons. FreeJ checks for
DLLs directly in each directory and in its `filter`, `generator`, `mixer2`
and `mixer3` subdirectories. IDs are the filenames without the `.dll` suffix.
`--frei0r-info` prints each registration with its kind, DLL path and any
load error. The Windows show host attaches filters and runs generators.
Mixer DLLs appear in the inventory.

`Filter("brightness")` selects the first usable filter DLL named
`brightness.dll`, then falls back to the embedded effect. Use
`Filter("dll:brightness")` to require the DLL and
`Filter("builtin:brightness")` to select the embedded effect directly.
`GeneratorLayer` accepts the same prefixes for source IDs.

Windows packaging downloads the latest stable frei0r Windows ZIP from GitHub
and checks its SHA-256 digest and x64 DLL imports. A release that depends on the
MSVC debug runtime cannot be packaged.

Three DLLs in frei0r 3.10.0 report initialization failure. Use the bare IDs
`autothresh0ld`, `colorenhance` and `pixs0r` to select the corrected built-in
filters. Packaging excludes only those exact DLL hashes and records them in
`share/doc/freej/provenance/frei0r-release.json`. Updated DLLs are tested
and selected automatically.

## Run a JavaScript show

```powershell
freej -j .\show.js
```

Windows includes these JavaScript layers.

| Layer | Common calls |
| --- | --- |
| `MovieLayer(filename)`, `ImageLayer(filename)` | Load a local movie or raster image. Call `image.analyze()` for edge maps, corners and contours. Use `analyze_rgba(vector.rgba("straight"))` for drawn pixels. |
| `VectorLayer(width, height)` | Draw with Cairo paths, curves, fills, strokes and gradients. Use `draw(target => ...)` for atomic redraws, `path()` for measured paths and `rgba()` for pixels. |
| `GeometryLayer(width, height)` | Draw pixels, rectangles, lines and circles. The scoped `draw()` target supports measured paths. |
| `SVGLayer(width, height)`, `LunaSvgLayer(width, height)` | Open local SVG or inline XML. Select elements by ID or CSS, edit their paint and transforms, then render the next frame. |
| `TextLayer()` | Set a system font family with `font()`, set `size()` and `color()`, then `print()`. Use `calculate_size()` for placement. |
| `GeneratorLayer(width, height, registration)` | Use a frei0r source such as `builtin:test_pat_B` or `dll:test_pat_B`. Set controls by name or one-based index. |

Attach layers with `add_layer(layer)` or `new Screen().add_layer(layer)` and
call `layer.start()` and `layer.stop()` to control visibility. Read the layer
dimensions with `layer.w` and `layer.h`, or the canvas with `get_width()` and
`get_height()`.
`layer.place({x,y,width,height,opacity}, fit)` accepts the existing
`contain`, `cover` or `stretch` fit and opacity from zero to one.
`layer.set_blit` supports `SDL`, `RGB`, `SRCALPHA` and `NEG`.
Create a unary effect with `new Filter("brightness")`, attach it with
`layer.add_filter(effect)` and change it with
`effect.set_parameter(1, 0.25)` or `effect.set_parameter("Brightness", 0.25)`.
Parameter indices start at one. Boolean, number, color, position and string
controls share the native filter host. A filter instance attaches to one layer.
All layer/filter wrappers remain rooted until the show ends, including after
an explicit `gc()`.

For whole-frame vector redraws, put `g.clear(0)` first in `draw(g => ...)`.
Windows prepares private scratch on the first drawing operation and omits the
old-pixel copy for this whole-surface replacement. Failed callbacks preserve
the previous picture. Empty callbacks keep the pixels and retain the established
immediate-painter reset. Straight-alpha conversion still covers every pixel
after a nonempty publication. See the [drawing work audit](#drawing-work-and-pixel-ownership)
for ownership, exact rounding and portable correctness checks.

`run()` and `run(0)` present one paced frame, so existing finite frame loops
make progress. Positive durations on Windows run playback for that many seconds.
The established Linux `run` callback continues to request one native frame;
portable shows should express timing as explicit frame loops, as the reference
does at 25 fps. `quit()` ends the show. Closing the window also interrupts
busy JavaScript and an active `run`, then releases the runtime and native media.
The first attached movie supplies BASE sound; other movies are silent and use
that clock. Silent movies and early audio EOF retain monotonic progression.

Windows live single steps use absolute fractional deadlines by default.
The budget includes JavaScript, drawing, the native request queue, rendering
and blocking presentation since the previous release to JavaScript. At 30 Hz,
10 ms of that work leaves about 23.33 ms to wait. Work or presentation that
already exhausts the budget adds no wait. Expired deadlines are discarded;
every JavaScript step still runs once. A slow index-based show can therefore
take longer than its nominal duration.

Use the explicit default or the compatibility selector for a show that already
compensates for the historical full post-frame delay:

```powershell
& $freej --pacing=deadline -j '.\show.js'
& $freej --pacing=legacy -j '.\show.js'
```

The separated forms `--pacing deadline` and `--pacing legacy` also work.
Malformed or duplicate selectors fail before loading a show. Legacy mode
requests the historical `round(1000/fps)` milliseconds after work (33 ms at
30 Hz). Selectors affect Windows live single steps only; positive `run(seconds)`,
positional movie playback, Linux timing and sample-indexed exports keep their
existing behavior. Put buffered diagnostics first when combining prefixes,
for example `--frame-stats=NEW_FILE --pacing=legacy -j show.js`.

The initial anchor is immediately before script evaluation, after runtime
creation. A changed `set_fps` value or the first primary movie attachment
starts a fresh pacing phase on return from that native call. Repeating the
same rate preserves the phase. Returning from a positive-duration run starts
a fresh phase for the next single step. Script teardown, cancellation, errors
in a step and a backwards monotonic observation discard old debt. `layer.stop()`
and `layer.start()` control visibility; they do not pause the host or its audio
clock. An internal suspension/re-entry also starts with a fresh phase.

Intentional waits run on the JavaScript worker in requests of at most 1 ms,
rounded up to SDL's ordinary millisecond sleep. The SDL owner continues
processing events, and cancellation is checked between requests. Operating
system scheduling can delay a wake; this request bound is not a measured
end-to-end cancellation guarantee. Pacing never changes system timer resolution,
repeats a JS callback, or replaces the primary played-sample clock.

Portable fake-clock checks cannot qualify a Windows display. Before release,
run the native suite including `windows-live-cli`, `windows-show`,
`windows-playback` and the PowerShell help check on the installed revision.
For a separately authorized physical display check, preload a simple fixture,
call `set_fps(30)` then run exactly 300 single steps; repeat at 60 Hz with 600
steps. Start collection after the rate call and retain every release, step
count and pixel checkpoint. For work that fits the budget, use 9.9–10.5 seconds
as the initial ten-second collection window with scheduling slack, report any
misses, and investigate failures rather than dropping steps. Repeat with explicit
deadline and legacy selectors, audio and early audio drain, positive-run/re-entry,
rate changes, close events and JS exceptions. Record display refresh, power,
adapter/driver, executable revision and diagnostics. Validate the full-quality
show separately; native cadence and display smoothness remain unverified by
the portable tests.

The first loaded movie, image, drawing or generator determines the live
canvas size. Local media paths resolve from the current directory. Windows
reports script, media and plugin errors on stderr and exits with status 1.

### Record while playing

```powershell
& $freej --record-show take.mkv -j '.\show.js'
```

This saves the live canvas as FFV1 video with elapsed presentation times.
Choose a new file and keep the canvas size fixed. The CPU encoder runs
synchronously and can slow playback. The recording excludes audio and
window letterboxing. Omit `--record-show` for ordinary playback.

## Render a JavaScript show

Run the bundled SVG example from the directory containing both its files.
Open the live window or use the headless PNG preview. Quote the frame list
in PowerShell. Inspect the rotating bolt and the square changing color in
the [contact sheet](editor.md#preview-several-frames) before writing the
48-frame lossless FFV1 Matroska video.

```powershell
$examples = Join-Path (Split-Path (Split-Path $freej)) 'share/freej/svg'
Set-Location $examples
& $freej -j '.\bolt-washer.js'
& $freej edit preview --show '.\bolt-washer.js' --size 320 192 --fps 24 --frames '0,12,24,36' -o "$env:TEMP/bolt-washer.png"
& $freej edit render --show '.\bolt-washer.js' --size 320 192 --fps 24 --duration 2 -o "$env:TEMP/bolt-washer.mkv"
```

Add `--monitor live` to the render command to watch at the requested cadence,
or `--monitor render` to watch at render speed. Closing this window lets the
render continue without a display. The default is `--monitor off`.

Export writes video only and uses the requested output cadence.
`run()` advances by one frame, and `run(seconds)` advances the corresponding
number of frames. A show that ends early reports an error. Choose a new
destination for each export.

The Windows guide covers the supported subset of the full skill. Saved
timeline and cue commands, timed text captions, live device capture,
controllers, PDF and Blender playback require other backends.

For a visible, audible desktop check, generate sixteen-second local inputs and
copy the exact reference show into their directory:

```powershell
python tests/windows/desktop-fixtures.py --output "C:\Shows\FreeJ demo" --size 640x360
Set-Location "C:\Shows\FreeJ demo"
freej -j .\show.js
```

The reference presents 100 logical control samples over about twelve seconds,
plus startup warmup. It fades SECOND over BASE for six seconds, animates its
brightness through 65 values over 7.68 seconds, then reveals transparent,
half-alpha and opaque PNG regions for the final three seconds. Only the
440 Hz BASE tone should be audible. Close during the fade to
check early termination, then launch again and let the script finish. The show
uses its BASE geometry and also runs on Linux with
`freej -s 640x360 -j show.js`.

`windows-show` executes this same script through each platform's default
`freej -j`. Its small exact lossless fixtures are decoded from the checked
`tests/windows/show-fixtures.json`, so both hosts receive identical bytes
without needing a fixture-generation executable on Linux. Tests sample actual
production viewports after holding each control value for three native
`run(0)` ticks. This preserves Linux's asynchronous native feed semantics while
comparing the same settled render phase on both hosts. All 308 native captures
are retained, and the third tick of each of 100 samples is checked against
independently computed LUT and integer composition pixels, allowing
one byte for SDL alpha rounding. Linux CI retains its full default DIRECTORY
suite with the qualified native brightness module in a fresh HOME, then runs
the same reference using a compatibility build linked to the pinned BUNDLE
archive with an empty HOME and no directory module. Both backend reports and
raw frames are retained. The harness writes identity and pixel reports before
asserting failures; always-run CI steps package the raw captures, reports and
logs in workspace-relative `linux-same-show-*` / `windows-same-show-*` evidence
ZIP artifacts, including when the main suite fails. Windows additionally checks BASE-only emitted
PCM, its master clock, early audio drain and bounded close/error paths.

## Drawing work and pixel ownership

The Windows show host paints into a Cairo ARGB32 image surface. `Drawing::frame`
in `src/windows/artwork.cpp` converts committed premultiplied pixels to a tight,
owned straight-alpha buffer. SVG uses its existing retained document renderer;
text publishes a newly sized Cairo surface. These paths preserve their existing
pixel and painter semantics.

### Scratch and publication

`draw(g => ...)` creates its target before preparing pixels. Its first drawing
operation allocates private scratch. Only a first vector `clear` omits the
previous-surface copy: `vector_clear` resets clipping and paints with SOURCE or
CLEAR, including translucent clear colors. Transforms do not restrict that
whole-target paint. Creating a path handle with `g.path()` alone does not prepare
pixels; the `g.beginPath()` target operation does.

Other first operations keep the copy. This includes state/path operations
before a later clear and GeometryLayer's no-argument clear, which uses the
current source and clip. No geometry, font, gradient or opacity simplification
is involved. Validated callbacks publish once; rejected, incomplete or throwing
callbacks discard scratch. A caught preparation exception still rejects the
transaction. Targets expire when their callback returns.

An empty successful callback resets the immediate painter as before, while
keeping the committed surface and its dirty state. This avoids both scratch
preparation and a later unnecessary conversion. A nonempty state-only callback
still publishes and marks pixels dirty. Immediate setters also retain their
existing dirty behavior.

Windows scratch is newly allocated for callbacks that reach a drawing target
operation and released or transferred at their end. It is not a cache.
Linux `CairoLayer::begin_drawing`
already retains one scratch surface and copies back on publication; its code
and locking are unchanged. Reusing Windows scratch would require a distinct
ownership change, validation after failure and dimension changes, and a memory
policy. That remains an opportunity for separate work.

### Conversion, stride and precision

`dirty_` becomes false only after the complete straight buffer has been filled.
Repeated `frame()` calls reuse it. Publication and immediate writes invalidate
it. `straight_.resize()` reuses capacity when possible; a failed growth leaves
the drawing dirty so a later call can retry. Shrinking retains capacity.

Each source row starts at Cairo's actual stride; each output row is `width * 4`
bytes. For valid premultiplied channels `c` and alpha `a`, the unchanged integer
conversion is:

| Alpha | Straight output |
| --- | --- |
| 0 | All channels zero, including hidden RGB |
| 255 | Original packed pixel |
| 1 through 254 | Each color channel is `(c * 255 + a / 2) / a`, integer division |

`rgba("straight")` copies these pixels into a new owned Uint8Array with explicit
RGBA channel packing. `rgba("premultiplied")` re-associates that buffer with the
existing rounded integer formula; it is not a direct exposure of Cairo memory.
Retained snapshot arrays therefore survive later draws and size changes.

At 1920 × 1200, one tight four-channel store contains 9,216,000 bytes. A
clear-first callback still allocates its Cairo target, executes the original
raster operations and converts the full published surface when consumed.
During a callback the old surface, scratch and any existing straight buffer
can coexist. At the 4096 × 4096 layer limit three tightly sized stores total
192 MiB. Retained vector capacity can exceed logical size: the audited
libstdc++ growth policy can reserve twice the previous element count. Two
64 MiB Cairo targets plus retained straight capacity can therefore approach
256 MiB per layer, before contexts, paths, groups, allocator overhead and
caller-owned snapshots. This implementation-specific payload bound is not
a process memory cap. All show layers remain rooted until the show ends.
Conversion diagnostics count processed output bytes and growth attempts;
they do not report the vector's allocated capacity in bytes.

The audited x86-64 musl Release conversion loop retains variable integer
division and scalar alpha branches. No SIMD, threading, partial redraw, alpha
fast-path approximation or compiler-target change was added. This observation
does not identify the instructions used inside Cairo or its raster libraries.

### Reproduce the portable controls

With an existing configured Linux static build and local SDK, run:

```sh
cmake --build BUILD --target windows-drawing-driver windows-drawing-conversion-driver
ctest --test-dir BUILD --no-tests=error --output-on-failure \
  -R '^windows-drawing-(atomic|work|cues|conversion-(alpha|padded|dirty|allocation|reload))$'
```

The driver compiles the actual Windows show and drawing sources against the
Linux SDK. It preserves wide-argument dispatch but stubs Windows DLL/generator
discovery. It does not validate Win32, Windows ABI, installed delivery or a
physical display. Its linked Linux registry needs an explicitly labeled
registration-only adapter for `builtin:` IDs; keep that separate from the
Linux source-alpha adapter and from an unmodified native Windows show.

The converter controls check alpha 0, 1, 127, 254 and 255 against an independent
rounding calculation, poisoned row padding, dirty reuse, allocation failure,
grow/shrink replacement and owned snapshots. SVG reload/close is checked only
with `FREEJ_WITH_LUNASVG=ON`; the OFF build reports SVG coverage as disabled.
The JS controls
compare overlapping radial glows, linear gradients and retained canvas history
with immediate drawing and retain individual case evidence in the build tree.

Optional test-driver counters use separate files:

| Evidence | Coverage |
| --- | --- |
| `FREEJ_DRAWING_COUNTS` | Real fixture image-surface creation attempts, failed creation and surface-source paint copies |
| `FREEJ_DRAWING_WORK` | Successful fixture surface payloads, retirement and peak live payload; Cairo paint/fill/stroke/paint-with-alpha calls; gradient construction calls |
| `--frame-stats=NEW_FILE` | Existing bounded dirty-conversion spans, processed output bytes and straight-buffer growth attempts |
| `FREEJ_DRAWING_CUES` and `FREEJ_DRAWING_CUE_DIRECTORY` | Selected native RGBA compositions at the real writer input, before preview scaling; the directory must already exist |

Fixture size defaults to 13 × 11; the test driver accepts
`FREEJ_DRAWING_WIDTH`/`FREEJ_DRAWING_HEIGHT` for a separately identified control.
Tracking is test-only. It excludes other-sized surfaces and internal Cairo,
allocator and GPU work. Gradient factories are counted across the test process.
Primitive calls are not covered-pixel counts. Raster stages also contain path
and state work. Bounded frame diagnostics must report overflow; truncated
spans cannot establish complete-show conversion totals.

Preview sheets scale their tiles; equality there does not establish native
pixel parity. The cue-capture control verifies two full 400 × 300 RGBA frames
independently of its scaled preview tiles. For a full-quality comparison use
the same inputs and cue indices for an eager-copy control and the changed
Windows drawing path, retain native writer-input RGBA cues or decode a lossless
export, and compare every native byte. Keep preview/contact sheets as visual
navigation and the Linux control independent. A saved copy or allocation is an
operation-count result; it establishes no frame-rate, completion-time or
acceleration benefit.

## Plan B future native handoff

Native full-quality Plan B playback remains unverified. Any new host session,
desktop capture or timing run requires explicit authorization for that host,
inputs and collection tools. This guide grants no remote access or hardware
test permission. Keep the existing Windows profile, packaging and automatic
GPU eligibility unchanged. `windows-lite` still reports a compiled-out GPU
backend; CPU fallback is valid behavior, not an accelerated result.

Before a future authorized run, bind the installed `freej.exe` path and SHA-256
to its producer commit/build receipt, architecture, profile, engine and actual
built-in/DLL providers. A nearby checkout is not an installed revision receipt.
Run the installed native tests, direct PowerShell help, script output,
off/auto/unsupported-driver and cancellation checks first. Preserve the existing
Setup/ZIP and desktop-scale matrix above. Record Windows build, physical display
refresh, drawable size and scaling, power source/mode, VSync/present mode,
adapter class/identity and exact backend/driver. Unknown provenance blocks a
comparison claim.

Use the complete native method and Plan B acceptance lane at
`share\doc\freej\skills\freej\guide\gpu-benchmarks.md` inside the ZIP or
installed application tree. It is beside the packaged skill's `windows.md`.
Setup also copies it to
`%USERPROFILE%\.agents\skills\freej\guide\gpu-benchmarks.md`; the portable
ZIP alone does not install that per-user copy. The Windows reference at
`share\doc\freej\windows.md` does not imply an adjacent benchmark guide;
use the packaged skill-guide path above. These paths describe packaging, not
an installed Windows validation performed by this report.
That method remains the authority for the existing moving
multilayer, single-layer control, resolution, mixed effects, recovery and
two-output gates. The following checklist is self-contained for this handoff:

| Lane | Required before interpreting a result |
|---|---|
| CPU baseline/candidate | Same native input/script/media/provider hashes, full geometry, gradients/glows, dimensions, opacity and clock; fixed declared binary pair; isolate deadline/legacy and drawing controls; no reduced Play substitution |
| Device experiment | Separately reviewed native integration; physical hardware-only selection; matching probe/attached/draw/completion identity; actual measured GPU draws/presents; current shader assets and small direct Vulkan checks cannot supply this |
| Repetitions | At least 60 completed warmup and 600 measured frames per run, three alternating matched repetitions; preserve order and every sample; reset warmup debt |
| Evidence | Native independent pixel baseline, full frame indices/cues/differences, recovery, memory series, CPU/submit/completion/transfer counters and fallback reasons; missing required counters remain unavailable |
| Required outcome | Stable memory, zero display downloads, zero measured GPU fallback, no extra completion misses; at least 15% median moving-workload CPU reduction OR 10% p95 completion reduction; single-layer p95 completion regression at most 5%, exact boundaries included |
| Separate lanes | Pixel readback versus display, paced versus uncapped, CPU submit versus actual completion; no present-only result labeled vector/composition acceleration |

Reject software, unknown or mixed devices/drivers, unknown installed revision,
refresh or power, changed inputs/quality/clock, partial warmup, fewer than
600 measured frames, fewer than three repetitions, missing/dropped records,
missing counters, fallback, failed native pixels/recovery, noisy results,
unstable memory, extra misses or threshold failures. Synthetic fixtures may
exercise these rejection rules but provide no physical performance evidence.
Keep validation readbacks out of display measurements. Preserve every failed
or unavailable lane alongside passing CPU checks. No report promotes a hardware
class without independent review and separately authorized implementation.

Time the original ten-second show independently: 1920 × 1200, 300 steps at
30 Hz and 600 at 60 Hz, the same native cue times and exactly 27 top/37 bottom
terminal rows. Preserve every JS step and measure setup, completion and actual
whole-show duration without changing the script to fit a benchmark quota.
The simple 9.9–10.5-second cadence sanity check above is distinct from full-show
acceptance. Test 720p/1080p 60/120-Hz targets separately; high-resolution
unfiltered controls cannot replace an unsupported >2048 filter input.
Sustained 60 Hz, p95 near 16.67 ms and accurate ten-second full-quality playback
remain unverified targets until this physical evidence exists.

The next authorized experiment should pair native CPU builds and isolate
deadline versus legacy pacing before adding any device path. Cairo raster,
gradients, full straight-alpha conversion, publication copies, mixer/present,
queue/completion work and resource budgets remain possible costs to measure.
The Linux audited still cache does not admit current Windows bundles. Retain
their ordinary plugin execution and keep direct shader, SDL integration,
display behavior and performance evidence separate.
