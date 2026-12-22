# CPU replay oracle

## Runtime selection

Native startup defaults to CPU (`--gpu off`). `--gpu auto` requests safe
discovery; `--gpu vulkan` requires Vulkan and fails if unavailable or
incompatible with `-S soft`, OpenGL or the timeline scheduler. `-s` and `-S`
retain their existing meanings. Live GPU rendering is currently unavailable.
`--gpu-info` chooses diagnostic auto and exits before runtime setup, scripts
or inputs. `--gpu off --gpu-info` skips discovery. Forced diagnostic Vulkan
permits software validation; auto requires a known hardware adapter.
The single startup diagnostic separates compiled, requested, probed and used
states. Readiness requires the exact 7x5 RGBA8 shader readback self-test.
`gpu-policy` injects observations only into the pure private policy;
`gpu-policy-cli` tests the real executable. No fake device environment controls
are accepted by production.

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
resolved backend, and defaults OFF. Strict static and portable profiles retain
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

## Live stacks and software editor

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
