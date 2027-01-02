# Windows native playback

## Embed FreeJ in an application

The [Windows SDK](https://github.com/dyne/freej/blob/master/doc/windows-sdk/README.md)
ships separately from Setup. Use `freej_play("show.js")` for a live window,
`freej_frames` for RGBA pixels or `freej_render` for a lossless MKV.
The SDK ZIP includes the DLLs, C header, import libraries, example and
licence notices. FreeJ is licensed under GPL-3.0-or-later.

Setup and the portable ZIP include the timeline editor in `freej.exe`.
Use `freej_play_project("cut.yaml")` to review an edit from your app or
`freej_render_project("cut.yaml", "cut.mkv")` to export it with sound.

## Find FreeJ from any project

Setup installs the `freej` skill in `%USERPROFILE%\.agents\skills\freej`.
Agents that scan this directory can use it after refreshing their skills.
The current-user default is `%LOCALAPPDATA%\Programs\FreeJ\bin\freej.exe`.
Setup adds the installed `bin` directory to your user PATH. Restart your
terminal application and run `freej --help`. To use the installed copy
in an already open PowerShell session, read its path from the registry.
This also works for custom installation directories.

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

## Play and edit a timeline

Run these commands in the directory containing a movie at least four seconds
long. For sound, add `--audio clip.mkv` to the first command and choose a
movie with an audio track.

```powershell
& $freej edit create cut.yaml --video clip.mkv --duration 4 --fps 25
& $freej edit play cut.yaml
& $freej edit render cut.yaml -o cut.mkv
& $freej edit verify cut.yaml cut.mkv
```

The player opens a timeline with a playhead. Press Space to pause, Right
to step one frame, Left to go back five seconds and Q to close. Edit
`cut.yaml` in a text editor, save it and press R in the player to reload.
Keep media paths relative to the project. You can also use JSON and
[edit commands](https://github.com/dyne/freej/blob/master/doc/editor.md)
to append clips or apply patches.

```powershell
& $freej edit validate cut.yaml
& $freej edit preview cut.yaml --frames '0,49,99' -o sheet.png
& $freej edit capabilities --json
& $freej edit --help
```

### Put a live JavaScript show on the timeline

Try the SDK's [live.yaml](https://github.com/dyne/freej/blob/master/doc/windows-sdk/live.yaml)
and [show.js](https://github.com/dyne/freej/blob/master/doc/windows-sdk/show.js)
in the same directory. Run these commands there.

```powershell
& $freej edit play live.yaml --allow-scripts
& $freej edit preview live.yaml --allow-scripts --frames '0,49,99' -o live.png
& $freej edit render live.yaml --allow-scripts -o live.mkv
```

Only pass `--allow-scripts` for projects and scripts you trust. Press R to
reload a saved change. The permission also covers reloaded scripts.

A `kind: show` asset names the script relative to the project and sets its
width and height. Register one callback and let FreeJ advance the clip.

```js
const layer = new VectorLayer(320, 192);
add_layer(layer);
layer.start();
on_show_frame(() => {
    const { frame } = show_time();
    layer.draw(g => {
        g.clear(0x101828ff);
        g.color(0x20b0a0ff);
        g.fillRect(frame * 3, 80, 20, 32);
    });
});
```

The clock starts at source frame zero. Trimming the start or seeking forward
runs the intervening callbacks. A backward seek replays the script from
zero. Use `show_time()` for animation and seed `srand()` for repeatable
randomness. Keep `run()` out of timeline scripts. Add sound on an audio track.

## Use Vulkan or Direct3D

FreeJ tries Vulkan, Direct3D 12 and Direct3D 11 in that order. If none can
draw, automatic mode uses the CPU. Check the driver from the desktop where
you plan to play the show.

```powershell
& $freej --gpu-info
& $freej --gpu=vulkan --gpu-info
& $freej --gpu=vulkan edit play cut.yaml
& $freej --gpu=direct3d12 -j show.js
& $freej --gpu=direct3d11 clip.mkv
& $freej --gpu=off edit play cut.yaml
```

`driver=vulkan draw=verified` records a test upload, draw, readback and
presentation call. Check actual scene work separately. If a forced driver
returns code 2, try `--gpu=auto` or `--gpu=off`. A remote session can expose
different drivers from the local desktop.

Choose `--gpu=vulkan` for eligible timeline composition during playback or
export. Vulkan can place, crop, rotate and blend clips, including live script
rasters and supported picture fades. JavaScript and title rasterisation run
on the CPU. Vulkan can blend their resulting rasters and reuse unchanged
uploads. An eligible post-title chain of native colour or spatial effects
can run on Vulkan. New Windows builds enable GPU effects by default.
Use `-DFREEJ_GPU_EFFECTS=OFF` to exclude them at configure time.
Vulkan can also composite a layer
prepared by an unsupported clip effect or Lanczos scaling on the CPU when
that layer has full opacity and the frame has other eligible GPU content.
WebM, version-1 extraction, geometry cues, mixers, track effects and
before-title effects use CPU composition.

Automatic mode and Direct3D can accelerate presentation. Saved-edit
composition stays on the CPU in those modes. Use `--gpu=off` for an explicit
software comparison. For playback details, add `--timings`. For export, read
`composition`, `composition_reason`, `composition_gpu_frames` and
`composition_gpu_draws` in the JSON report. Put `--frame-stats=NEW_FILE`
before `--gpu` when you need per-frame counters.

The Vulkan editor compositor defaults to a 64 MiB payload budget.
`FREEJ_EDITOR_GPU_BUDGET_MIB` accepts whole numbers from 1 to 1024. The
working set includes uploads, scratch textures, readback and frames still
in flight. An over-budget working set uses CPU composition. A forced
Vulkan export that cannot start on an eligible timeline reports an error.
A later failure preserves an existing destination.

For staged hardware decode during playback, see the
[hardware video guide](https://github.com/dyne/freej/blob/master/doc/hardware-video.md).
Offline timeline delivery uses the software decoder.

### Play or capture a standalone show

Use a trusted `show.js` from its media directory. Use new paths for the
diagnostic files and recordings.

```powershell
& $freej --frame-stats=show-display.jsonl --gpu=vulkan -j show.js
& $freej --frame-stats=show-recording.jsonl --gpu=off --record-show show-take.mkv -j show.js
& $freej --frame-stats=show-export.jsonl --gpu=off edit render --show show.js --size 320 192 --fps 25 --duration 4 -o show-indexed.mkv
```

In a Vulkan-enabled build, an eligible clear frame plays through one Vulkan
device. FreeJ uploads the movie and script layers, composites them and shows
the result without downloading the canvas. Scaling that requires CPU
resampling, unsupported blends and accumulation use CPU composition. A
minimised window can defer presentation while the show clock continues.
Recording and indexed export use CPU composition for the pixels they deliver.

In the JSONL, a `transfer` span tagged with `pixel_observer` charges its
`counts.bytes` to that reader for the numbered `source_frame`. A CPU result
or a lease already in memory charges zero GPU download bytes. Tagged `pack`
spans count CPU copies or conversions. For display, a `present` span with a
call count records a submitted presentation. These counters describe FreeJ
operations and logical bytes. Scanout, driver overhead and device time
require separate measurement.

`freej_frames` delivers packed, top-down RGBA8 from the requested indexed
picture. The callback may use those bytes until it returns. Copy any bytes
needed later, and return a nonzero value to stop the request.
Within FreeJ, readers can retain up to two observed generations. Those CPU
leases leave the device free to present newer pictures.

### Encode H.264

```powershell
& $freej --gpu=vulkan edit render cut.yaml --preset h264 -o cut-h264.mkv --json
& $freej edit render --show show.js --size 320 192 --fps 25 --duration 4 --preset h264 -o show-h264.mkv
```

The project report lists `composition` and the `video_encoder` that
opened. FreeJ tries Intel Quick Sync, NVIDIA NVENC, AMD AMF and finally
software x264. To require an encoder, set `$env:FREEJ_H264_ENCODER` to
`h264_qsv`, `h264_nvenc`, `h264_amf` or `libx264`. Remove the variable to
restore automatic selection. A forced encoder that cannot open at the
requested size fails before the output is written. Encoder choice is
independent of the display driver.

Vulkan timeline export reads back each composed picture. By default it
reads RGBA for host colour conversion. Set `$env:FREEJ_EDITOR_GPU_NV12 = '1'`
to opt in to NV12 readback for eligible H.264 timeline output. The GPU
converts the picture and transfers the planes through host memory to the
encoder. Standalone show export uses CPU composition.

H.264 is lossy and needs even dimensions. Omit `--preset h264` for lossless
FFV1. Standalone shows export silent video. Saved edits include the audio mix.

Matched Windows CI exercised software x264 and forced encoder errors.
Headless Windows checks exercised Vulkan composition and matched CPU
output. Physical presentation, staged hardware decoding and Quick Sync,
AMF and NVENC remain unverified in the
[cross-platform checks](https://github.com/dyne/freej/blob/master/doc/gpu-benchmarks.md#cross-platform-checks).

## Build dependencies

The Windows workflow installs SDL3_ttf, FFTW and libsamplerate alongside
SDL3 and FFmpeg with libavfilter. The editor uses BTrack for beat analysis,
Clay for layout and SDL_gfx for geometry. Their notices ship with FreeJ,
along with the DejaVu font licence. `FREEJ_GPU=AUTO` in CMake builds the Vulkan
compositor when SDL and the bundled shaders are available.

## Freeze a filtered still

In Windows JavaScript shows, `ImageLayer.freeze(seconds)` evaluates the
current one-input CPU filter chain once and returns a detached ImageLayer.
Use a finite nonnegative time. Place and start the result independently.
The original image and its filters remain live. Calling freeze on a stateful
filter advances that instance once. `analyze()` reads each image's source
pixels, so call it on the returned image to inspect the filtered result.

Save this as `edges.js` beside a 1920 x 1200 `desktop.png` and run
`freej -j edges.js`. Check for `freeze` first on older builds.

```js
const source = new ImageLayer("desktop.png");
source.add_filter(new Filter("builtin:sobel"));
const edges = source.freeze(0);
add_layer(edges);
edges.start();
set_fps(30);
for (let i = 0; i < 90; ++i) {
    edges.place({x: 0, y: 0, width: edges.w, height: edges.h, opacity: i / 89}, "stretch");
    run(0);
}
```

Freeze during setup. The show owns detached images until teardown and
allows 64 MiB total for their rasters. Filtered dimensions must be multiples
of eight from 8 through 2048. The same method is available inside Windows
JavaScript show clips using `on_show_frame`. It does not create a saved
timeline effect or a disk file. A saved edit can still export a PNG with
`edit frame`.

## Live show placement and diagnostics

With `--gpu=vulkan`, a clear live show can composite scaled image and
vector layers, including stretch, contain and cover. Admission checks SDL
pixel alpha and linear sampling. Unsupported operations and exhausted
resources use CPU composition. The live Vulkan payload limit is 128 MiB.
Recording still uses the CPU show path. Unchanged post-filter pixels can
reuse their preceding upload across position and opacity changes.

With `--pacing=deadline`, Windows live Vulkan prefers mailbox presentation,
then immediate presentation if supported. Immediate mode can tear. Set
`$env:SDL_RENDER_VSYNC='1'` before launching FreeJ to keep VSync. Legacy
pacing keeps VSync. Use `present_mode` to see which mode was selected.
`missed_deadlines` counts extra expired slots at each step. Report the first
step separately because setup can consume multiple slots.

The Windows drawing target lacks `g.effectGroup`. Draw soft light on a
separate VectorLayer and place it behind the sharp layer. Existing
frei0r filters run on the CPU, including with Vulkan composition.

Read `compositor` and `presenter` separately in frame statistics. Check
`fallback`, `layer_index`, `source_size`, `placement_size`, `upload_bytes`,
`upload_cache_hits`, `draw_passes` and `cpu_filter_calls`. A frame with
`detail_complete: false` can still have complete stage totals. Device
execution time remains unavailable. For a hardware check, build the
`windows-live-placement` target and run `tests/windows/windows-live-placement.exe`
from the build tree. It compares Vulkan readback to the CPU mixer.

### Native Sobel and glow

Windows live shows use the same Filter constructor for GPU, native CPU
and frei0r effects. The new prefixes and parameter dictionary require a
build newer than 2.31.0. Save this example
as `effects.js` beside a 1920 x 1200 PNG and run
`freej --gpu=vulkan --pacing=deadline -j effects.js`.

```js
set_fps(30);
const edges = new ImageLayer("desktop.png");
const light = new VectorLayer(640, 400);
edges.add_filter(new Filter("sobel"));
const glow = new Filter("glow", {radius: 4, color: 0x40eafe});
light.add_filter(glow);
for (const layer of [edges, light]) {
    add_layer(layer);
    layer.start();
}
light.place({x: 0, y: 0, width: 1920, height: 1200, opacity: 1}, "stretch");
for (let i = 0; i < 300; ++i) {
    light.draw(g => {
        g.clear(0);
        g.color(0xffffffff);
        g.fillRect(2*i, 180, 32, 4);
    });
    run(0);
}
```

Filters run in attachment order before placement and opacity.

| Filter name | Windows live behavior |
|---|---|
| `sobel`, `glow` | Prefer GPU, then native CPU. Names without a matching implementation use the frei0r registry. |
| `gpu:sobel`, `gpu:glow` | Require live GPU execution. Unavailable routes raise a script error. |
| `native:sobel`, `native:glow` | Use the portable CPU implementation. |
| `frei0r:sobel` | Use the frei0r plugin search path, including overrides. |
| `builtin:sobel`, `dll:sobel` | Keep the packaged and DLL lookup rules. |

Consecutive GPU effects at the end of a chain share textures. Earlier
automatic effects run on the CPU when a later filter needs CPU pixels.
Adding a CPU stage after a forced GPU filter raises an error. For
`freeze()`, software playback or export, use automatic names. The
Linux legacy layer host accepts `frei0r:` and rejects forced GPU and
native requests. This API leaves Picture and timeline routing unchanged.

Sobel keeps the outer pixels and alpha.
Glow uses integer controls. Radius ranges from 0 to 8 source pixels,
threshold, spread and gain from 0 to 255, and color is packed RGB.
Defaults are 4, 192, 48, 255 and 0xffb05b respectively. Zero gain
leaves pixels unchanged. For a fixed ImageLayer, `freeze(0)` includes the native
effect and avoids rendering it every step.

GPU execution requires a Vulkan build with `-DFREEJ_GPU_EFFECTS=ON`
and an eligible live frame. Windows builds default to ON. Software
playback, snapshots, recording and show exports use the shared CPU
operations. A DLL with a similar name retains its own behavior.
Check `gpu_effect_passes` for one Sobel pass or four glow passes
(two at radius zero). These are included in `draw_passes`.

### Reproduce live measurements

Use a fresh private directory containing a synthetic 1920 x 1200
`fixture.png`. For the application comparison, also copy the reference
`Splash.ps1` and `splash.js` there and run the first command below. Set
`$repo` to the checkout and `$freej` to the absolute executable path.
The fixture generator also works without the reference files.

```powershell
.\Splash.ps1 -Image fixture.png -Mode PrepareLive -FullQuality
python "$repo/tests/windows/live-workload.py" .
foreach ($case in 'control','glow','stretch','animated','sobel','frozen','native-sobel','native-glow','live','poses') {
    if (!(Test-Path "$case.js")) { continue }
    foreach ($gpu in 'off','vulkan') {
        $trace = "$case-$gpu-$(New-Guid).jsonl"
        & $freej "--frame-stats=$trace" --frame-stats-limit=100000 "--gpu=$gpu" --pacing=deadline -j "$case.js"
    }
}
```

Reverse backend order for the next run. Repeat live playback without
the two frame statistics arguments to compare process time and memory.
The application loop uses wall time. The pose loop repeats each of
1.6, 3.3, 5.5 and 7.6 seconds 75 times. Exclude setup and the terminal
tail from interval percentiles. See [Windows measurements](windows-live-benchmark.md).

## Test a native Windows build

The Windows suite checks the editor, playback and show export. Setup and
ZIP tests use SDL's dummy display to check CPU fallback, forced-driver
errors and frame consistency. For a live driver check, run `--gpu-info`
and play a clip on the target machine.

Run these commands in a prepared Windows build environment.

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

## Effects and plugins

The `windows-lite` profile uses UCRT64, a pinned SpiderMonkey build and
the latest stable [frei0r Windows x64 release](https://github.com/dyne/frei0r/releases/latest).
FreeJ builds against the header in that ZIP, tests its DLLs and ships the
same files with Setup, the portable ZIP and the SDK. Version 3.10.0 supplies
163 plugins. Run `freej --frei0r-info` to see your installed set.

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

All Windows packages put the frei0r DLLs in `frei0r-1` beside the application executable. FreeJ searches that directory automatically. To use an additional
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

`Filter("brightness")` selects the first usable brightness DLL.
`Filter("dll:brightness")` also searches the configured directories first.
Older scripts can use `Filter("builtin:brightness")` to skip overrides
and select the packaged DLL. `GeneratorLayer` accepts the same prefixes.

The workflow checks the upstream ZIP's SHA-256 digest and rejects DLLs
that require the MSVC debug runtime. See `provenance/frei0r-release.json`
for hashes and source links, and `licenses/frei0r-release` for the upstream
licence and authors.

FreeJ ships every upstream DLL unchanged. If a plugin returns zero from
`f0r_init()`, `freej --frei0r-info` marks it unavailable. Other plugins
remain usable.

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
Filter names, provider prefixes and parameter names ignore ASCII case.
For example, `new Filter("GPU:Glow", {Radius: 4})` and
`new Filter("gpu:glow", {radius: 4})` select the same effect.
String parameter values retain their original case.
Set initial values with `new Filter("frei0r:brightness", {Brightness: 0.25})`.
Use two-element arrays for frei0r positions and three for frei0r colors.
Use `glow.set_parameter("radius", 2)` to animate a value after construction.
Parameter indices start at one. Boolean, number, color, position and string
controls share the native filter host. A filter instance attaches to one layer.
All layer/filter wrappers remain rooted until the show ends, including after
an explicit `gc()`.

### Batch polyline points

In native builds with polyline batching, pass a flat sequence of x,y
pairs to `path(points)` or directly to `stroke(points, options)`.
Older builds may ignore extra arguments to `path()`. Check a known
length before relying on batching across versions.

```js
const layer = new VectorLayer(320, 160);
const xy = new Float64Array([8, 120, 80, 20, 200, 80, 310, 32]);
const route = layer.path(xy);
layer.draw(g => {
    g.clear(0);
    g.lineWidth = 3;
    g.stroke(xy, {color: 0x4488ff80});
    g.stroke(route, {end: 0.6, color: 0xffffffff});
});
```

Use a dense numeric array or an unshared `Float32Array` or `Float64Array`.
Each batch starts one open contour with 2 to 65,537 points. Coordinates
must be finite and between -32768 and 32767 inclusive. A measured path
owns its geometry, so the input buffer can be reused immediately. Use
`route.trim()`, `route.pointAt()` and `route.closePath()` as usual.
For repeated strokes, build the path once. The direct form suits a
single stroke and leaves the current drawing path intact.

See [optimization notes](freej-optimization.md) for measurements and remaining work.

### Vector redraws

For whole-frame vector redraws, put `g.clear(0)` first in `draw(g => ...)`.
Windows prepares private scratch on the first drawing operation and omits the
old-pixel copy for this whole-surface replacement. Failed callbacks preserve
the previous picture. Empty callbacks keep the pixels and retain the established
immediate-painter reset. Straight-alpha conversion still covers every pixel
after a nonempty publication. See the [drawing work audit](#drawing-work-and-pixel-ownership)
for ownership, exact rounding and portable correctness checks.

`run()` and `run(0)` present one paced frame, so existing finite frame loops
make progress. Positive durations on Windows run playback for that many seconds.
For portable shows, use `on_show_frame()` or advance one frame at a time with `run(0)`. `quit()` ends the show. Closing the window also interrupts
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

Live device capture, controllers, PDF and Blender playback require other backends.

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
test permission. Record the selected display driver. A verified presentation test
does not measure vector drawing or compositing performance.

Before a future authorized run, bind the installed `freej.exe` path and SHA-256
to its producer commit/build receipt, architecture, profile, engine and actual
built-in/DLL providers. A nearby checkout is not an installed revision receipt.
Run the installed native tests, direct PowerShell help, script output,
off/auto/unsupported-driver and cancellation checks first. Preserve the existing
Setup and ZIP checks. Test both 800×600 and 1280×720 at 100% and 150% scaling. Record Windows build, physical display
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
