# CPU replay oracle

`gpu-fusion` compares all observable outputs of 40 ordered scalar/fused/unfused
cases against an independent byte oracle. It checks a three-op chain (draw 1/3),
even parity (1/2), nine-op split (2/9), observed intermediates (3/3), asymmetric
soft key (3/7), and real plugin/temporal/branch/spatial/alpha barriers (2/6).
Exact observation indices and split positions are asserted independently, and
barriers must remain 3/1/3 after observation flags are cleared. The real frei0r
mixer trace requires exactly one update per invocation and protects immutable
input bytes; plugin cases obey its native multiple-of-eight contract, while
native kernels retain odd geometries. Order/plugin substitutions and dropped
quantization/clamping controls discriminate. Invalid later steps and target 0
cannot execute earlier callbacks. Failed outputs, exceptions and post-plugin
GPU submission failure never replay callbacks. Tests also retain another token
on the same output through a chain, preserve fresh frame identities/timestamps,
measure pipeline reuse/retry and require zero display-only downloads.

`gpu-spatial` checks an independent exponential Gaussian kernel derivation and
640 exact byte fixtures: 576 covering constant, impulse, border, hidden RGB,
odd and thin geometry, every radius 0–8 and the supplied-time/seed generator,
plus 64 direct checker and solid cases matched in the browser. Held clocks,
phase wrap, INT64_MAX and seek returns use fixed independent expected pixels. Four
driver mutations (radius, clock, seed, hidden RGB) and three oracle alternatives
(transparent-black edges, missing vertical pass, incorrect normalization) must
change bytes. Sixteen invalid requests reject before allocation. A separate
513-frame GPU-only blur run measures two allocations/1224 payload bytes, zero
uploads/downloads and fixed residency; held real-fence completion prevents early
scratch retirement. Budget rejection, scratch allocation rollback, worker
admission and owner retry/pixel identity also run with actual counters.

`gpu-color` runs an independent Python code-value oracle against the native
scalar twin in every native profile. With the GPU backend built, it also tests
explicit disabled admission or actual Vulkan output, as selected by
`FREEJ_GPU_EFFECTS`. Captures identify the path and driver. The 135 fixtures
cover neutral/extreme color parameters, 1/17/257-wide ramps, transparent RGB,
green and asymmetric keys, inclusive thresholds and soft edges. Forty-one
invalid requests reject before allocation. Neutralized parameters, shifted
threshold, swapped key channels and zeroed hidden RGB must each differ from
the independent expected bytes. Enabled checks require exact bytes, one pipeline
across parameter changes, worker rejection, a fresh cache after owner retry and
zero display-only downloads. Software Vulkan establishes correctness, not
hardware acceleration. Default effects remain off.

## Runtime selection

Native startup defaults to CPU (`--gpu off`). `--gpu auto` requests safe
discovery; `--gpu vulkan` requires Vulkan and fails if unavailable or
incompatible with `-S soft`, OpenGL or the timeline scheduler. `-s` and `-S`
retain their existing meanings. Explicit live Vulkan enables the private SDL
window path; unqualified auto remains on CPU. Headless dummy/offscreen startup
does not enable the live path.
`--gpu-info` chooses diagnostic auto and exits before runtime setup, scripts
or inputs. `--gpu off --gpu-info` skips discovery. Forced diagnostic Vulkan
permits software validation; auto requires a known hardware adapter.
The single startup diagnostic separates compiled, requested, probed and used
states. Readiness requires the exact 7x5 RGBA8 shader readback self-test.
Startup reports probe usage; the first real live presentation emits a separate
`used=vulkan stage=present` diagnostic.
`gpu-policy` injects observations only into the pure private policy;
`gpu-policy-cli` tests the real executable. No fake device environment controls
are accepted by production.

`gpu-present` owns a private dynamically allocated Xvfb display with TCP
disabled and a small event-driven X11 window-manager fixture. It renders a
checkerboard with corner markers and a pinned TTF caption at 400×300 and
1280×720, at 100%/150% font scale. Actual X11 captures match both the logical
target and an independent CPU composition. Three changed drawable extents per
case (including odd ratios and downscale) match SDL's real nearest surface
scale. This is software Vulkan validation, not hardware qualification.
The no-bridge control must fail the GPU-present assertion. Successful null
acquisition and zero extent are injected separately; minimized windows also
defer under actual window-manager state, restore submits matching content,
fullscreen/resize retain window identity and close events remain visible.
Cancelled dispatch never creates a window surface. Display-only counters must
show zero downloads before explicit validation captures.

`gpu-observe` uses that same isolated window fixture and tests forced capture
before presentation, exactly one logical download per generation, equal-clock
generation changes, actual encoder-worker leases and CPU-oracle YUV conversion,
old leases across resize/detach, raw Picture override/expiry, clear/resize before
composition, mutable get_surface/coords write-through and retained pointers.
It rejects cross-viewport observations while a CPU surface is locked and runs
an offscreen CPU viewport on a worker before SDL event initialization. Two
encoders remain attached during destruction to exercise teardown. When the test
profile enables GD, saved PNG pixels and screenshot open failure are checked;
its JSON records explicitly whether that optional branch executed.

`gpu-probe` exercises an invalid ICD and missing loader, then runs CPU playback
in the same invocation after a failed automatic probe. `gpu-offscreen` renders
through SDL's offscreen video backend without a window. Set
`FREEJ_GPU_TEST_ICD` to an explicit software Vulkan ICD and ensure its library is
discoverable to require all real-draw, injected shader/target failure, channel
swap and recovery controls. Without this explicit gate, no Vulkan device is
reported as a CTest skip; it never qualifies a backend. Auto uses SDL's hardware
requirement. Forced validation identifies exact known software driver names,
and otherwise reports unknown adapter identity without parsing device names.
An auto result labeled hardware means SDL's hardware filter accepted it; that
filter also accepts virtual GPUs. It does not identify a physical adapter or
establish acceleration.
Optional driver properties are bounded and single-line; absent ones say unknown.

The probe balances its SDL video reference and destroys every owned resource
before returning. It submits and waits only during startup/self-test, outside
live Contexts and locks. The fenced 140-byte download is not part of live frames.
On Linux with system SpiderMonkey, the GPU-enabled CLI retains its existing
mozjs dependency directly so its environment interposer can find libc. The
library itself has no new GPU entry point. Moving GPU calls inside libfreej or
exposing them to SDK consumers requires revisiting this interposer boundary:
an indirectly loaded system mozjs can fail to resolve its underlying setenv.

## Optional backend build selection

`FREEJ_GPU=AUTO|ON|OFF` controls compilation separately from runtime driver
availability. `OFF` skips GPU probes and adds no private backend target.
`ON` requires SDL GPU headers and linked entry points plus embedded shader
inputs. `AUTO` prints the reason when those inputs cannot be used. The probe
links an executable against the selected SDL target, including in cross builds,
and never runs it. No configure step creates a GPU device.

`FREEJ_GPU_VULKAN=ON|OFF` selects the SPIR-V path independently of SDL linkage.
With Vulkan disabled there is currently no enabled shader format, so AUTO
resolves OFF and ON fails. `FREEJ_GPU_EFFECTS=ON|OFF` is subordinate to the
resolved backend. It defaults ON for Windows and shared glibc Linux
builds and OFF for musl. Strict static and portable profiles retain
their CPU build policy. Neither option adds a Vulkan loader or SDK to FreeJ's
link interface or installed pkg-config metadata.

`gpu-configure` uses local compile/link fixtures, including unavailable headers,
unresolved symbols and reconfiguration after changed inputs. It requires no
alternate installed SDL SDK or shader compiler. Static/shared SDL qualification
is a separate build gate against real selected SDK targets. Tracked, validated
SPIR-V is embedded by CMake without a runtime shader compiler or shader files.
See [the private shader contract](../../src/gpu/shaders/README.md) for regeneration,
resource bindings, uniform layouts, entry points and artifact provenance.

## Frozen surface oracle

`gpu-reference-replay` runs eight fixed ticks twice with seed `0x5eed1234`.
It uses actual SDL CPU surface blits, with no window, renderer or GPU device.
Two asymmetric BGRA tiles use explicit row pitches (28 and 16 bytes), nearest
scaling, negative placement, straight alpha and transparent pixels with hidden
RGB. The 9 by 7 destination pitch is 48 bytes. Guards check every padding byte.
Captures contain visible row-major BGRA bytes separately from stride metadata.

`reference.json` freezes the SDL 3.4.20 baseline before GPU backend changes.
The comparator does not generate or update expectations. Future changes must
preserve these values; a changed SDL or platform implementation is a mismatch
to investigate, not permission to refresh the file. `mixer-reference` remains
the independent production Blitter oracle. This surface replay does not yet
exercise live ViewPort traversal or the software editor; those have a separate
fixture below.

`gpu-reference-mutation` flips one green bit at frame 3, coordinate (2,1), after
rendering. The same comparator must reject it and report frame, coordinate,
channel, expected/actual value, row stride and physical byte offset. Both tests
save compact captures and JSON SHA256 manifests in their build evidence paths.
Golden input rows also detect changes to the generator or source strides.

Run with `ctest --test-dir BUILD --no-tests=error --output-on-failure -R
'^(gpu-reference-(replay|mutation)|mixer-reference|movie-replay-test)$'`.

## CPU scene and delivery references

The scene reference starts at FreeJ `714164a50beb51cba2b0148a94848ad26cd6ad82`
with SpiderMonkey 161.0.1 and the locked repository SDKs. The web fixture
records the baseline WASM and packaged source digests, dimensions, ordered
ticks in seconds, pointer events and SHA-256 of every top-first straight
RGBA8 frame. Each pass starts a fresh scene. Tests execute the published Node
runtime and the browser's production CPU worker before the Canvas 2D
compositor. Canvas display and pointer mapping have separate browser checks.

| Fixture | Routes and expected output |
|---|---|
| Integer vector placement | Linux and portable Windows host bindings and WASI share the independent per-pixel rectangle/background oracle. The browser worker also checks its exact frame. |
| Mixed frei0r chain | Node and the browser worker exercise generator, vector, straight source-over, invert and mixer at ordered ticks. Independent pixel anchors and full-frame hashes pin the output. Native SDL layer blends have their own `mixer-reference` and `gpu-cpu-reference` contracts. |
| Bolt and washer | Node and the browser worker run the packaged retained SVG at rest, rotated, recolored and restored. Native SVG document and animation tests have their own fixture and do not establish browser coverage. |
| Liquid emblem | The native script host observes eight fixed time/filter revisions via `picture_sample`, including filter attachment and removal. Node and the browser worker run the packaged WASI chain over four fixed times. All three routes share golden bytes at the matched time/filter states. The extra native attachment states exercise the native layer lifecycle only. |
| Two outputs | Both WASI hosts exercise the indexed `renderFrames` display and recording callbacks in render and live modes. The oracle checks every byte, index and exact `index / 60` timestamp. Presentation mutates its copy while the writer still receives the intended bytes. Browser callback coverage uses the WASI runtime API. Native multi-window GPU and file recording remain separate tests. |

The Node suite flips a red bit and an alpha bit, reverses asymmetric rows and
shifts a timestamp in separate controls. Each must fail the same check as the
unmodified reference. Golden captures have no update mode. From the repository
root, run `node website/live/tests/runtime.mjs PACKAGE` and
`node website/live/tests/browser.mjs website/.vitepress/dist /freej/` after
building the site with the same package at `website/public/freej-live`.
For browser screenshot evidence,
set `FREEJ_BROWSER_VIEWPORT` to a value such as `390x844@2/150` (CSS width
and height, DPR, font percentage) and set `FREEJ_BROWSER_SCREENSHOTS` to the
destination directory.

## Live stacks and software editor

`transition-scalar` is available with GPU OFF and with BUNDLE/strict profiles;
`gpu-transition` adds Vulkan comparisons. Each executes 432 cases across three
widths (1,17,31), asymmetric RGBA/alpha ramps, both input orders, all six native
kernels and twelve clock samples, including both endpoints, the midpoint,
before and after the interval, backward seeks and repeats. Python independently
reconstructs all output bytes. Coloured matte vectors discriminate swapped red/blue coefficients,
green-only and unweighted luma; grayscale127/128/129 discriminates inclusive
midpoint thresholds. Four GPU mutations change clock, input order, direction
or matte binding and must fail comparisons. Fifteen invalid requests select
exact reasons with no allocation/submission, including an unexpected third
image for a two-input kernel. Large-clock checks cover overflow-safe sampling.

The real KIND2/MODEL0 fixture runs through FilterInstance's CPU mixer host in
every process: native dynamic module in DIRECTORY, builtin descriptor in BUNDLE.
Tests verify ordered channels, exact supplied double timestamp, caller-input
isolation and init/construct/update2/destruct/deinit trace. Its pixels differ
from native crossfade, and its plugin identity is rejected by native GPU
admission. No substitution occurs. Device controls prove one pipeline build
across the animated batch, a fresh build after retire/restart, worker rejection
and no stale epoch use. Normal CPU/GPU captures stay independent; mutations
retain every case hash/mismatch and their first differing frame.

`gpu-linear` compares six production linear modes through the live CPU blitter
with the Vulkan placement shader. Eleven 256x256 RGBA planes exhaust all byte
pairs per channel, including six REDMASK thresholds (0,1,127,128,254,255).
Asymmetric odd-width tiles exercise final opacity 0,1,127,128,254,255.
The opacity-128 case leaves part of the destination outside coverage. A
separate byte oracle checks add, subtract, absolute difference and multiply
against both native captures. Normal captures retain every CPU/GPU byte, mismatch count, maximum
error and first coordinate. Exact rejection controls cover every remaining
linear name, PAST/history, custom callbacks and undefined mask parameters with
unchanged allocation/submission counters. Five deliberately wrong operations
must produce mismatches: SUB instead of MEAN's registered ADD alias,
absolute subtraction, add instead of MULT, shifted mask threshold and opacity.

`gpu-cpu-reference` checks four synthetic stacks at 17 by 11 pixels:

- One changing movie; ticks 2–4 hold its published generation and placement
  while only rotation changes (0, 90, 180 degrees).
- Two changing videos under a static asymmetric logo and raster caption with
  transparent holes. The caption uses generated pixels rather than a font.
- Eight moving translucent asymmetric tiles, including alpha 0/1/127/254/255.
- Eight moving tiles over the retained no-clear canvas, exercising feedback.

Each stack runs eight ticks through `ViewPort::blit_layers` on a real
`SdlScreen(true)` with an 80-byte target pitch. Padded source rows are copied
through the production immutable frame publisher; its normalized pitch is
recorded separately. Thirty nonrotated frames are compared to the portable
mixer using the same operations as `tests/mixer/reference.cpp`. The two
rotation frames retain their own frozen hashes. `mixer-reference` remains the
independent historical pixel regression and runs alongside this test.

The actual show callback dispatcher executes `clock.js`. Its `show_time()`
checks and emitted per-callback trace verify the script clock and cardinality,
including the last tick. Output and source generations come from acquired
FrameAccess leases. Captured lease bytes must match visible rows exactly;
steady-clock publication timestamps are intentionally excluded from equality.
Focus changes select actual live layers; a second fixed-focus run must retain
the same pixels. Reversed layer attachment and forced clear must change visible
pixels at a reported frame/coordinate/channel/stride. Missing callbacks,
suppression of the last callback, and an invalid script clock are also rejected.

Separate real `edit swatch` runs exercise one- and two-movie software editor
projects at ticks 0, 3 and 7, twice. The single movie matches an independent
arithmetic RGB oracle; both editor cases match frozen output hashes. These
editor cases have the editor's clear/alpha contract, independently of live
feedback. No GUI or GPU is needed. The fixture encoder is the existing system
FFmpeg tool; raw input hashes are frozen, while container hashes stay in run
provenance to accommodate muxer metadata differences.

`scenes.json` freezes raw inputs, script digest, per-tick controls, observed
generations and visible output hashes. There is no update mode. Each run uses
a newly allocated owned directory under the CTest evidence directory; the
latest.json file points to it. Run the test with `ctest --test-dir BUILD
--no-tests=error --output-on-failure -R '^gpu-cpu-reference$'`.

## Replay costs and deadlines

Configure with `BUILD_TESTING=ON` and build `gpu-replay-driver`. Its opt-in
thread-local hooks observe the real Layer filter path, SdlScreen placement
(including transforms/crop) and Blitter blend calls. They emit no production
logging; unbound test builds skip clocks. `BUILD_TESTING=OFF` compiles the hooks
and their TLS state out of the three production translation units entirely.
No installed header or object layout changes are needed.

The shared generator creates changing synthetic movie pixels, static logo and
raster caption, or moving translucent tiles. It measures generated source
preparation and publication rather than a movie codec. Source hashes include
padded input rows. The benchmark uses the actual offscreen live CPU traversal
and captures each completed output generation. It does not evaluate JavaScript;
its synthetic control clock is explicitly recorded as tick/25. The separate
scene test above checks actual show callback clocks.

For example, from a configured build's runtime environment:

```sh
BUILD/tests/gpu-replay-driver run.json one-movie 1920 1080 24 4 paced 40000 0 none
BUILD/tests/gpu-replay-driver run-4k.json eight-translucent-tiles 3840 2160 24 4 unpaced 40000 0 none
```

Arguments after the output path are scene, width, height, measured sample
count, warmup count, pacing mode, frame period in microseconds, injected delay
in microseconds, and delay phase (`none`, `warmup`, or `measured`). All four
scene names above are supported. Cold setup and the first cold frame are
reported separately. Exactly the requested warmup frames and cold frame are
excluded from p50/p95/p99, computed by nearest rank on measured samples.
Small runs, including the 24-sample resolution probes, provide smoke evidence.
They do not qualify hardware or establish cache-cold performance.

Wall-clock spans, process CPU time and peak process RSS are separate. Source
preparation excludes nested filter time; no effects are configured, so filter
time describes the actual empty filtering path on movie publications. Placement
and blend are children of compose. Completion spans actual frame start through
CPU pixel materialization. Do not sum overlapping durations. Upload/download
and submit are zero for this synchronous CPU path. Presentation wait is zero
with an explicit offscreen reason; `cadence_wait_ns` measures pacing only and
is exactly zero in unpaced mode. Pacing is not a measurement of display refresh.

Each paced release/deadline is fixed relative to a steady-clock epoch. A late
frame completes after its deadline; lateness includes a missed release after
an overloaded preceding tick. Unpaced deadlines allow one period from each
actual release. Hashing, JSON construction and I/O occur outside the scheduled
loop. Scalar records use reserved memory. A deliberate delay longer than the
period must be detected even when the host is already slow.

`gpu-replay-metrics` runs tiny paced/unpaced workloads and warmup/measured delay
controls, verifies complete field sets and actual filter calls, recomputes
percentiles, and rejects corrupt counts, categories, fields and pacing values.
The same verifier can inspect retained 1080p/4K JSON. High-resolution runs stay
outside CTest/PR checks; preserve their commands, environment and input/output
hashes with timing JSON. `latest.json` identifies each tiny run's owned directory.

`gpu-fallback` runs twenty-four real live sequences with an independent CPU viewport,
logical GPU readback and native window comparison. Failed claim, allocation,
submission, presentation and readback waits; resource pressure; Picture expiry;
mutable observations; valid CPU history and complete history loss have distinct
reason/transition expectations. A real show callback, virtual stateful filter,
controller and SDL audio stream are counted against presented frame IDs. The
post-freeze source mutation and writable-operator controls reject rereads and
immutable-lease mutation. Per-frame native bytes and paired SHA256 digests are
retained with the trace. Forced failures terminate at their expected tick and
cancelled teardown still releases ownership safely.

A separate fresh process qualifies test auto, then selects a genuinely missing
Vulkan loader before viewport initialization. Nine CPU frames preserve actual
script/filter/audio/controller counts, window identity and independent pixels
without fatal status or repeated startup diagnostics. The same missing loader
in forced mode fails before playback and leaves no native window. Production
auto remains unqualified. The red control fails viewport initialization on the
uncorrected startup path.

Thrown encoding/presentation and failed/thrown pre-present encoder captures have
auto and forced controls. A deliberately throwing CPU blitter executes once and
propagates rather than becoming a GPU retry. Twelve additional observation
controls cover first encoder capture followed by present loss (no double blend),
clear/resize without composition, failed clear with/without an old CPU snapshot,
failed resize, mutable exposure and CPU-base materialization. Failed new clears
commit blank even when an old nonblank revision survives. Missing prior content
keeps L6's single warning/reset distinct. Raw comparisons and paired digests are
retained for these controls too.

The same private Xvfb fixture runs the production CLI with byte-identical
`show-replay/video.js` and `scene.js`, locked Brightness provider, actual Vulkan
draw/present counters, all script cue markers and scripted quit. CPU, unavailable
ICD, headless driver lists and unqualified auto controls distinguish selection
from playback. Optional missing Xvfb skips only without a forced ICD. No physical
hardware recovery or acceleration claim follows from software Vulkan.

`gpu-placement` uses frozen immutable sources, actual textured Vulkan draws
and L5 resource-pool targets. Twenty captures compare byte-for-byte to live
`SdlScreen::blit`: 18 textured draws and two clear-only empty/offscreen frames.
Fixtures cover odd sizes, labeled transparent corners, one-pixel borders,
negative/partial/offscreen placement, reappearance with a stale hidden flag,
integer/fractional/reversed nearest zoom, 90/37 degree rotation, anisotropic
zoom ignored during rotation, layout after transform and exact contain fit.
Four actual CPU captures qualify explicit preselection for resized contain,
resized cover and antialiased zoom/rotation. A valid SDL transform baseline and
eight input controls verify exact reasons, including supported-empty zero source
and rejected zero output, without driver mutation. Shifted sampling must break both plain and rotated
captures. Each run retains paired raw CPU/GPU bytes, hashes, mismatch counts,
maximum differences and first x/y/channel in its private output directory.
Forced `FREEJ_GPU_TEST_ICD` makes device absence a failure; optional device
absence otherwise skips. Software Vulkan establishes pixel behavior only.

`gpu-blend-core` compares actual Vulkan output to each intermediate and final
live SdlScreen frame in two/eight-layer stacks. Normal and SDL CPU-feature-mask
`-all` processes cover copy, ALPHA, SRCALPHA; alpha 0/1/127/128/254/255; source
widths 1/3/4/5/8/9/17 with left/right clipping; layer opacity 0/1/127/254/255;
transparent saturated RGB and half-transparent destinations. ALPHA boundary
fixtures include visible native `0x00ff0000` pixels. Opacity-127 cases use padded
CPU target rows and verify their sentinel bytes. First copy layers exercise the
default operation without selecting a mode. ALPHA boundary
parameters pass through ordinary Parameter::set and preserve its existing
double-storage/float-read behavior. Packed CPU and GPU streams retain exact
per-prefix offsets, lengths, hashes, mismatches and first x/y/channel.
Separate wrong-alpha, wrong-fade and (when applicable) wrong-tail controls must
discriminate. Scratch controls verify budget rejection without allocations,
allocation rollback, fenced reuse, detach accounting and complete teardown.

`gpu-history` replays display-only and explicit-validation modes. Twenty-six
paired sequence frames compare against live CPU SdlScreen blits: moving partial
layers, alternating clear/empty stacks, raw Picture override/expiry, aborted
departure and resize, two recoverable failed submissions and the next success,
whole-frame CPU fallback and GPU return, valid-snapshot device recovery and one
warned reset without a snapshot. A held real fence prevents prior-target reuse.
Twenty-eight source productions occur once; fresh CPU viewport attachment on
resize restores the already frozen lease without calling the producer again.
Output/CPU fallback leases preserve input timestamps. Regular display replay
has zero downloads; explicit transition/readback costs and timing are separate.

Eight additional controls cover invalid/overflowing extents, worker rejection,
idempotent close with ID reuse, stale-epoch close, dispatch retry, pin cleanup
reordered loss/retry with clear/resize and repeated missing-content loss,
and a real 16-byte-payload budget with successful dependent CPU readback.
The forced-clear mutation must break no-clear frames. Packed captures retain
per-frame offsets, hashes and first mismatch coordinates. Test-only fence
settling provides deterministic pacing without sleeps or downloads; production
admission remains nonblocking. Each mode records its driver, elapsed time,
transfer/commit counters, warning/reset count and exact run command/environment.

## Multiple outputs

`gpu-multi-output` uses two actual live SDL windows on the production native
owner. Cloned immutable picture leases upload once; one drawable changes from
80x60 to 60x80 and is compared to SDL's CPU nearest scaler. Distinct ordinary
sources with equal generation numbers stay attached to their own lists. Six
completed alternating frame pairs, one logical resize and a clipped no-clear
history update retain independent CPU/GPU/window captures. Raw ARGB comparisons
include alpha; visible RGB captures and frame/source/target identities are kept
separately. Early detach, unbound/crossed presentation and equal-size crossed
history are rejected. Two independent production DeviceOwners account for one
upload per immutable source each and reject another device's token. The missing-bridge control must
fail before any GPU claim is counted. No source is attached to multiple lists.

`gpu-output-isolation` exercises the actual Context frame loop with concurrent
1280x720 and 720x1280 SDL windows and rasterized text at 100% and 150%. The JS
show clock, SDL window-ID key/close routing and actual queued audio samples
advance once per tick. A tick-varying colored source marker proves the surviving
window shows fresh pixels while its sibling is busy. A selected output's real
submitted fence completions are held; no-clear, pending clear, logical resize,
minimize/restore and hot-close/reopen preserve independent serials and history.
Window failure falls back locally. A subsequent shared-device loss uses real
encoder snapshots on both GPU outputs and recovers without a missing-history
reset. A separate Context case explicitly consumes fresh skipped-tick CPU bytes
without advancing the show again. Normal, CPU and X11 window captures compare
exactly; raw ARGB/PPM evidence is losslessly compressed and hash-verified per
run. Tick and release timings are observations on software Vulkan, without a
hardware/driver latency claim.

## Rollout measurements

`gpu-rollout-compare` is a short six-scene accounting and parity check. It
rejects a missing bridge, wrong sample count, wrong deadline accounting,
display download and missing presentation. Its arbitrary frei0r CPU mixer
has no trace I/O and works with DIRECTORY and BUNDLE providers. Raw samples
are JSONL and matched validation outputs are hashes, avoiding frame archives.
See [benchmark method](../../doc/gpu-benchmarks.md) for the full, separate
qualification invocation and the limits of submission and completion timing.
