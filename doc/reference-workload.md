# Local show reference identities

Before comparing show output, freeze the inputs and identify each executable
separately. `tests/reference-workload.py` records a versioned local JSON manifest
and verifies it against the current files. It uses only Python's standard
library and Git. It runs each explicitly supplied local CLI with `--gpu-info`
and `edit capabilities --json`;
it does not render, capture a desktop, measure performance, or contact a service.
Keep the specification, manifest, supplied archive and generated media outside
the source checkout. They can contain private paths. Do not commit supplied
projects, their scripts, captures or reference videos.

```bash
python3 -B tests/reference-workload.py record --spec /private/identity-spec.json \
  --output /private/identity.json
python3 -B tests/reference-workload.py verify /private/identity.json
ctest --test-dir /path/to/build -R '^reference-workload-identity$' \
  --no-tests=error --output-on-failure --output-junit /private/identity-tests.xml
```

The specification has this structure. Every file path must refer to an existing
local file. Populate the expected input digests independently before recording;
verification is an integrity check, not a signature or proof of authenticity.

```json
{
  "schema": 1,
  "archive": {
    "path": "/private/project.zip",
    "sha256": "expected archive SHA-256",
    "script_member": "splash.js",
    "cues_member": "cues.csv"
  },
  "brief": {"path": "/private/brief.md", "sha256": "expected brief SHA-256"},
  "scripts": [{
    "id": "literal30", "path": "/private/show30.js",
    "quality": "full-quality", "origin": "archive-generated", "adapter": "literal"
  }],
  "media": [{
    "id": "desktop", "path": "/private/desktop.png", "origin": "synthetic",
    "generator_files": ["/private/fixture-generator.js", "/private/reference.rgb"]
  }],
  "executables": [{
    "id": "clean", "path": "/path/to/build/src/freej", "origin": "clean-build",
    "build_binary": "/path/to/build/src/freej", "build_dir": "/path/to/build",
    "source": "/path/to/source",
    "sdk_files": ["/path/to/toolchain.cmake", "/path/to/sdk/provenance.json",
                  "/path/to/bundle/lib/libfrei0r-bundle-static.a"]
  }],
  "unknowns": {
    "native_windows": {"value": null, "reason": "native installation unavailable"},
    "original_desktop": {"value": null, "reason": "no captured desktop supplied"},
    "physical_gpu": {"value": null, "reason": "no physical device run"}
  }
}
```

Use separate executable entries for a staged CLI and a fresh build. The staged
entry's `build_binary` names its producer's binary; their SHA-256 must agree.
The CMake cache must belong to the declared source root and identify a static
Release build with the bundled frei0r provider. Preserve the actual build
command, successful build result, relevant SDK archives/provenance, CLI output
and comparison evidence beside the manifest. Include toolchain, engine and
effect-bundle provenance in `sdk_files`, including the actual bundle archive.
The CLI must report its own executable hash, bundled provider and registered
Sobel; the provider's archive hash must match a supplied SDK file.
A binary hash and local cache establish
byte identity and declared lineage; they cannot independently attest which
commit was compiled. That remains an explicit unknown in each executable entry.

The manifest stores every archive member's name, size and digest, numeric cues,
the expected brief/archive digests, script/media hashes and origins, complete
CMake cache flags, SDK file hashes, CLI GPU report and current Git identities.
Native Windows installation, original desktop and physical GPU evidence remain
explicitly unknown in this host-only lane. A CPU-only CLI report does not
identify a Vulkan driver or establish GPU execution. A separate software shader
diagnostic does not establish SDL renderer behavior.

For the full-quality Plan B lane, the generated file must end with the exact
archive script bytes. Its only prefix is the 30 or 60 Hz indexed header with
`live=0`, `showFps=0` and all 128 × 40 luminance cells, optionally preceded by
one of the two audited Linux constructor wrappers (`linux-id` or
`linux-srcalpha`). The SRCALPHA wrapper changes only that show's VectorLayer
attachment. It does not change FreeJ's global defaults. Arbitrary prepended
code, altered suffixes, truncated luma, live clocks and reduced launcher Play
cannot claim full quality. Record reduced Play separately with
`quality: "reduced-play"` and `origin: "launcher-play"`. Such an entry never
serves as a full-quality reference. This check freezes script structure and
input identity; image dimensions, decoded pixels and choreography still require
the separate normal-show frame oracle. Synthetic cell luminance does not
reproduce the Windows image scaler.

Dirty source identity is reproducible: hash the bytes from
`git diff --binary HEAD --`, enumerate `git ls-files --others --exclude-standard -z`
in byte-sorted order, and record each untracked file's relative path, byte count
and SHA-256. Hash the canonical JSON object with keys `tracked_diff_sha256` and
`untracked` using sorted keys, ASCII escaping and separators `,` and `:`. The
manifest preserves this object and its digest, so untracked deliverables are
part of the candidate. Keep build products, private fixtures and evidence out
of the source tree. Any changed source, executable, SDK, media, script or cache
invalidates dependent recorded evidence; rerecord only after inspecting the
change and rerunning the affected checks.

This correctness lane makes no native Windows, physical GPU, display cadence
or throughput claim. Future device validation needs separate authorization,
the installed native revision and actual draw/readback evidence. Follow
[GPU benchmarks](gpu-benchmarks.md) for that later procedure, including clearing
software ICD overrides and selecting a GPU-capable dynamic build.

## Script and timeline baselines

Run the portable contract and timeline checks from a strict static Linux
build. The Windows drawing driver exercises the Windows show host with Linux
SDL and the portable filter provider. Win32, the installed DLL inventory and
audio devices require native Windows evidence.

```bash
FREEJ_SHOW_PARITY_EVIDENCE=/path/to/new/reference-run \
  ctest --test-dir /path/to/build --no-tests=error --output-on-failure \
  -R '^(windows-show|show-output-parity|edit-clock|edit-show-delivery|edit-play-audio-transport|freej-script-show-reload|freej-script-scheduling)$' \
  --output-junit /path/to/focused.xml
```

Use an absent evidence path with an existing parent. The runner retains
the fixture sources, original Matroska exports, probe JSON, decoded samples,
command output and hashes. Use a new directory for later builds. Compare
`timeline/{live,overlap}-1-rgba.stdout` and
`timeline/overlap-1-pcm.stdout` against the retained baseline byte for byte,
and compare the video timestamp lists and audio frame clocks in the probe
JSON separately. Keep the two original runs as inputs for later comparisons.

The two hosts agree on one picture for `run(0)`, rejection of a string
duration, rejection of a zero rate, and attachment of the bundled
`brightness` filter. Linux accepts `set_fps(241)` and ignores extra
arguments. The portable Windows host requires one argument and a rate in
the range 1–240. Duplicate layer attachment returns false on Linux and
throws in the portable Windows host. An unknown filter logs a lookup error
on Linux before attachment rejects the result. The portable Windows host
throws during lookup. A live show that reaches `quit()` exits with status 1
on Linux and 0 in the portable Windows driver. Script reload is a Linux
entry point, exercised separately by `freej-script-show-reload`.

The CPU export cases use the unchanged `doc/windows-sdk/live.yaml` and
`show.js`, then two locally generated scripts and a generated mono PCM
signal. The first export has 100 pictures at 25 fps. The second has eight
pictures, with the upper script active on frames 2–5 and a local clock
starting at zero. Its transparent half is flattened against black and
covers the lower clip during the overlap. Both cases render twice and
check the decoded RGBA against the fixture geometry. The overlap also
checks all 15,360 float PCM samples against the generated WAV, including
audio frame clock continuity. The comparison rejects one changed pixel and
one shifted video timestamp in separate decoded-sample controls.
`edit-clock` checks the same-picture backward seek at the composition
boundary. `edit-play-audio-transport` exercises backward seek and
transactional reload through the Linux player.

The SDK example has GPL-3.0-or-later headers. The generated scripts, timeline
and test signal come from the GPL-3.0-or-later harness under
`tests/windows/show-outputs.py`, which generates its media locally. See
`COPYING` for the license text.

## CPU frame-boundary costs

Use the strict static Release build from this checkout. The CPU runner checks
the reported renderer, executable digest, CMake source path and bundled
frei0r inventory. It records the current Git revision and dirty digest,
including untracked files. The build directory and its source checkout
establish declared provenance. Embedded commit attestation stays unknown.

```bash
python3 -B tests/gpu/rollout.py cpu-reference \
  --freej /path/to/strict-build/src/freej --profile matrix --output /path/to/cpu-reference
ctest --test-dir /path/to/strict-build --no-tests=error --output-on-failure \
  -R '^(gpu-rollout-ci-controls|gpu-renderer-matrix-controls|gpu-reference-cost-counters)$' \
  --output-junit /path/to/counter-checks.xml
```

The matrix runs all five scenes at 1920 × 1080 and 3840 × 2160 at 60 fps.
Each cell exports 12 frames, with two opening frames excluded from writer
percentiles and budget counts. The CI profile renders two six-frame passes
per scene at 80 × 60, excluding one opening frame per pass from those
statistics. The renderer writes every frame in every pass.

| Scene | Generated input |
|---|---|
| Single | One stationary, full-canvas geometry layer |
| Moving | Full-canvas base and two vector layers with moving rectangles |
| Mixed | Full-canvas base and a moving vector tile with bundled brightness and Sobel filters |
| Scripted | An indexed callback with seed 0 draws a new stroked path on a vector layer |
| Movie | A generated RGB FFV1 test pattern placed as a video clip on the timeline |

The fixture code and generated scripts, timeline and movie are licensed
GPL-3.0-or-later. All input is generated locally. See `COPYING` for the
license text. Each run keeps the inputs, FFV1 outputs, diagnostic traces,
probe and RGBA frame hashes, process usage and exact commands under a new
`cpu-reference-*` directory. The report records both tools' version output
paths, CPU model and affinity. Archive the entire directory with the build
and SDK identities. For a paired run, use the same scene, size, cadence,
preset, warm-up and frame counts. Check the rendered frame hashes and
timestamps before comparing performance.

Writer p50 and p95 are nearest-rank durations from a writer call to its
return. The budget count compares each measured writer duration with
1/60 second. The process wall time and throughput include setup, warm-up,
final drain, muxing and exit. The trace also records the intervals before
the first writer call and after the last writer return. Those intervals
include other work in their respective portions of the run. Process CPU
time is reported as user and system time, and peak RSS is in bytes.

Stage time sums observed scope durations. Nested or concurrent scopes can
overlap. The raw traces retain attribution gaps, including the return
intervals crossed by asynchronous writer work. The runner requires complete
indexed writer spans and their payload counts. It records observed packing,
composition, filter, raster, transfer and wait scopes where present.
Uninstrumented decode, presentation, encoder colour conversion and aggregate
host copy counts stay unknown. An observed payload byte is the size of that
operation's input or output. The strict build reports GPU
operations compiled out. Hardware qualification, bus traffic, device
memory, release-to-completion latency and paced deadline misses stay unknown.

The CI control rejects a missing writer frame, a missing writer byte count,
the wrong renderer, a stale source revision and a synthetic hardware claim.
Independent decoding checks the frame inventory, indexed timestamps and
RGBA hashes. Both CI passes must match. The movie's exact timeline tick
selects the last decoded source picture at or before that time. The
independently probed source timestamps define the expected sample map,
including holds where Matroska rounds the source timestamp up. Use the
matched physical trials in
[GPU benchmarks](gpu-benchmarks.md) to measure presentation on real devices.

## Implementation ownership at the reference revision

| Responsibility | Shared code | Host-specific code and policy |
|---|---|---|
| SpiderMonkey globals and arguments | `src/script_values.cpp`, `src/show_contract.cpp` | `src/context_js.cpp`, `src/layer_js.cpp`, `src/filter_js.cpp` and `src/jsparser.cpp` select Linux implementations or the Windows registration lists in `src/windows/{context_bindings,layer_bindings,filter_bindings,script_parser}.inc`. The two lists carry host differences in rate validation, attachment, error handling and shutdown. |
| Script clocks and lifetime | `src/engine/playback.cpp` and `src/engine/frame_step.cpp` own reusable scheduling primitives | Linux context and script lifetime live in `src/context.cpp` and `src/jsparser.cpp`. The Windows host owns the event-thread handoff, BASE audio clock and live shutdown in `src/windows/playback.cpp`. |
| Timeline script composition | `src/editor/sequence.cpp` and `src/engine/composition_tick.cpp` own sequence placement and completion | `src/editor/show.cpp` and `src/windows/timeline.cpp` supply separate `TimelineShow::frame` implementations and canvas packing. |
| Presentation, pixel packing and copies | `src/show_export.cpp` owns the standalone writer and monitor surface transfer | `src/editor/render.cpp` packs composed words into FFmpeg frames. `src/windows/playback.cpp` and `src/windows/timeline.cpp` convert SDL surfaces at their host boundaries. `src/windows/presenter.cpp` owns the Windows presentation path. |
| Delivery configuration and packet submission | `src/editor/delivery.cpp` handles editor presets and admission. `src/media/h264.h` provides H.264 configuration helpers. | Packet submission and drain loops appear in `src/editor/render.cpp`, `src/show_export.cpp` and `src/gpu/record_file.cpp`. The latter owns live VA-API and software recording conversion and queue admission. |
| Decode and format conversion | `src/media/movie_decoder.cpp` owns decoded video frames and plane output. `src/media/hardware_decode.h` selects supported decode devices. | `src/gpu/record_file.cpp` and `src/editor/render.cpp` configure separate FFmpeg conversion paths. `src/gpu/color_gpu.cpp` owns the GPU colour conversion path. |
| Optional GPU work and packaging | `src/gpu/device_policy.cpp`, `src/gpu/device_owner.cpp` and `src/gpu/resource_budget.h` own device decisions and limits | `CMakeLists.txt` and `src/CMakeLists.txt` choose build profiles. `src/editor/{play,render}.cpp` gate editor GPU code with `FREEJ_GPU_REVIEW`. The Windows entry point in `src/windows/main.cpp` owns its platform startup and dispatch. |

Update the inventory at each reviewed PR tip. Record the owning file or
symbol, the duplicate code removed, the remaining host policy and the tests
that exercised it. Use the current owner until a replacement has passed
review.

| PR group | Ownership to recheck at review |
|---|---|
| L1–L3 | SpiderMonkey registration, script timing, playback and delivery policy |
| L4–L5 | Timeline GPU composition, export admission and device budget |
| L6–L7 | H.264 setup, submission, drain and Linux encode selection |
| L8–L11 | Frame ownership, colour conversion, decode and device sharing |
| L12–L15 | Mixed compositions, standalone shows and installed Windows ownership |

## Normal-show frame oracle

Keep the literal generated show, the Linux ID-only control and the Linux
SRCALPHA control as separate files. The literal Windows filter selector can
fail on Linux with `script_error` and `filter not found: builtin:sobel`. Record
the actual status and diagnostic. The ID-only control can run successfully
while hiding the desktop behind transparent vectors; a successful tool exit
cannot make those black frames a full-quality reference. Keep live=1 and
launcher Play results separate from the indexed live=0, showFps=0 lane.

Generate and inspect both normal contact sheets before exporting. Use the
unchanged original script suffix and the explicitly labeled SRCALPHA Linux
adapter from the fixture procedure. From the directory holding those inputs:

```bash
freej edit preview --show alpha30.js --size 1920 1200 --fps 30 \
  --frames 0,15,36,72,105,135,165,198,225,255,285,299 -o sheet30.png
freej edit preview --show alpha60.js --size 1920 1200 --fps 60 \
  --frames 0,30,72,144,210,270,330,396,450,510,570,599 -o sheet60.png
# Inspect opening, scan, gathering ridges, fingerprint, wordmark and return.
# Compare each sheet with the separately retained host reference of that rate.
# Use new destination names; do not overwrite or regenerate reference goldens.
freej edit render --show alpha30.js --size 1920 1200 --fps 30 \
  --duration 10 -o output30.mkv
freej edit render --show alpha60.js --size 1920 1200 --fps 60 \
  --duration 10 -o output60.mkv
```

Then run the independent decoder checks from the source checkout. Every output
directory below must be new and have an existing parent:

```bash
python3 -B tests/reference-frames.py images \
  --reference /private/host-sheet30.png --actual /private/sheet30.png \
  --output /private/sheet-comparison30
python3 -B tests/reference-frames.py images \
  --reference /private/host-sheet60.png --actual /private/sheet60.png \
  --output /private/sheet-comparison60
python3 -B tests/reference-frames.py movies \
  --first /private/output30.mkv --second /private/output60.mkv \
  --opening-rgb /private/reference.rgb --output /private/frame-comparison
ctest --test-dir /path/to/build -R '^reference-workload-(identity|frames)$' \
  --no-tests=error --output-on-failure --output-junit /private/reference-tests.xml
```

The image command compares decoded RGBA exactly and writes a paired image,
an absolute RGB difference image and metrics. Compare against both host sheets
to retain the scan, fingerprint and wordmark witness; comparing the two new
movies to each other alone could accept a shared rendering defect. The normal
preview sheet includes thumbnails and frame-number labels. Its dimensions are
distinct from the native export canvas, and labels differ between rates.

The movie command requires RGB FFV1 at native 1920 × 1200, exactly 300 and 600
decoded pictures and ten seconds. It checks every presentation timestamp
against its indexed sample rounded to the nearest container timestamp unit,
strictly increasing timestamps and an excluded ten-second
endpoint. It streams all decoded RGBA bytes, retains every frame's hash,
compares all 300 common timestamps exactly, checks both openings against the
synthetic raw RGB and verifies exactly 27 full-width top rows and 37 bottom
rows of the terminal color. The two terminal pictures must also match. It
emits a paired sheet of common native samples, absolute differences and a JSON
report containing maximum/mean absolute channel errors, counts outside the
zero-error limit, worst coordinates and all mismatches. Successful raw decoding
and exact byte counts are required; metadata alone cannot satisfy the oracle.

Exit 0 means the selected comparison passed. Exit 1 means picture, geometry,
sample count or clock mismatch. Exit 2 means a tool or local file failed. Keep
the report, independent probe JSON, decoder errors, original movie bytes,
reference digests, exact commands, UTC observations and build/input identities.
The regression CTest uses small synthetic FFV1 fixtures and checks corrupted
channels, hidden RGB and alpha, wrong openings, dimensions, cadence, counts,
endpoints, margins, tool failure and decoder cleanup. Full-size show results
remain local evidence rather than checked-in private media.

This compares final composed exports. For bgra/rgba storage it also compares
stored alpha; for bgr0/rgb24, the decoder supplies opaque alpha and cannot
establish source-alpha preservation. The report identifies this distinction.
It does not inspect unpublished internal vector buffers, reproduce a Windows scaler,
prove native Windows presentation or measure playback performance. It changes
no blend defaults, geometry, filters, quality settings or GPU eligibility.
