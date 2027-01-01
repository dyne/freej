# Native GPU benchmark method

Native Vulkan display qualification remains open on x86_64 and ARM64.
The [Linux offscreen export results](#linux-offscreen-export) cover one
separate delivery workload.
Software Vulkan observations do not establish hardware benefit or eligibility.
Keep automatic selection conservative until a class has measured pixel,
recovery, memory and deadline evidence.

The original Plan B composition proposal keeps one device and bounded resources.
The 64 MiB payload budget cannot hold three full-size 1920 × 1200 source
generations, their upload buffers and two targets, even before scratch storage.
The initial lane calls for CPU composition of accumulating history and
known CPU consumers. Small direct Vulkan checks validate two shaders.
The native SDL and file-delivery checks below have their own results.

The source checkout contains ownership and recovery details in
`doc/plan-b-composition.md` and shader reproduction and integration limits in
`doc/plan-b-shader-check.md`. These research pages belong with the source
checkout and are not installed with the runtime package.

Build the `gpu-rollout-driver` target in an optimized compatibility build.
`ctest --test-dir BUILD --no-tests=error --output-on-failure -R '^gpu-rollout-compare$'`
runs a short accounting and pixel check. It owns a private Xvfb when available;
an absent adapter skips unless `FREEJ_GPU_TEST_ICD` or `--require-gpu` requires it.
No package installation or driver provisioning occurs. DIRECTORY builds supply
`BUILD/tests/libgpu-rollout-effect.so`; BUNDLE builds supply `builtin`.

On an actual adapter and the operator's display, run exclusively, with no
concurrent build or other benchmark:

```sh
python3 tests/gpu/rollout.py --driver BUILD/tests/gpu-rollout-driver \
  --plugin BUILD/tests/libgpu-rollout-effect.so --output evidence \
  --qualification --native-display --require-gpu \
  --power-state AC-performance --refresh-hz 60 --present-mode observed-default
```

Record the actual power and presentation observations; omit unknown values
instead of assuming the example. Native display mode preserves the caller's
adapter, display and Mesa cache settings. Local software checks use a private
32 MiB Mesa cache, removed afterward. Disabling shader caching caused severe
software timing regressions on the measured host and is unsuitable for a
representative warmed comparison.

Qualification uses 60 warmup and 600 measured frames per run at 1920×1080 and
3840×2160, three repetitions in alternating off/Vulkan/auto order. The source
generator is the L2 CPU reference Tile: one moving synthetic movie, two videos
with logo/caption, eight translucent tiles and no-clear history. Mixed frei0r
and two-output variants extend the same inputs. Single-layer timing uses a
plain untransformed control: the historical L2 rotating single is a separate
capability probe. The 4K rotation probe exceeds the conservative CPU transform
extent limit and remains unsupported; no resource budget is raised for testing.

Display and completion are separate lanes. Display samples measure preparation
through `show()` return, with zero full-frame downloads. Completion samples
add a native resource drain without readback and include CPU time through the
drain. Service time excludes cadence waiting; release-to-return and
release-to-completion include scheduling debt. Completion deadlines are judged
at completion. Warmup debt is reset before measurement. Physical scanout
latency is unknown in both lanes. Display polling cannot establish completion.

Pixel validation runs separately at matched ticks against the independent CPU
screen. Validation hashes and device/probe identities accompany asset digests.
Samples are buffered and serialized after timing; observation overhead can
still affect scheduling and is disclosed. Process CPU on software Vulkan also
includes software driver workers. Device bytes count FreeJ payload allocations,
not all driver memory. Peak RSS is a high-water mark, not a leak measurement.

`--quick-high-resolution` uses short diagnostic counts at both resolutions.
`--stress 3000` adds a separate two-output resize, source replacement and detach
cycle, verifies the changed extent and source identity, and compares every
validated frame. Its streaming observations are untimed. Inspect host resident
memory and device bytes after warmup and across matching size phases; a rising
trend requires investigation. API validation layers and hardware validation
must be reported as unavailable when the host does not supply them.

Retain `checks.json`, raw JSONL, `summaries.json`, `report.json` and `table.md`
with the exact executable, plugin and build-cache digests. Tables report median
and range across repetitions, nearest-rank p50/p95/p99, misses and changes from
off. Requested Vulkan with CPU fallback and zero GPU draws is CPU work; a
presentation count alone never qualifies GPU acceleration. Preserve failures
and unknown hardware alongside successful software checks.

## Cross-platform checks

The pinned Windows base and shared-engine candidate used matching toolchain
and dependency inputs. All 49 common tests passed both runs. The candidate
also passed the show-request and decoder-policy tests. Both builds matched
100 reference show samples against Linux at the same timestamps. Windows
CI checked isolated Setup, the external SDK client, software x264 and
forced encoder errors.
[Base Windows CI](https://github.com/dyne/freej/actions/runs/53133800550)
· [Candidate Windows CI](https://github.com/dyne/freej/actions/runs/53142977615)

The matching candidate portable binaries also ran in a headless Windows
session with Intel Iris Xe. A Vulkan probe recorded a draw. The Direct3D 11
and 12 probes could not create a swap chain in that session. CPU and Vulkan
renders matched on the standalone show, live clip and saved edit. Linux
CPU reference renders matched their 100 decoded FFV1 pictures and video
timestamps for each output, including PCM and audio packet timing for the
saved edit. The SDK and editor checks covered script denial, seek, reload,
teardown and reopening.

The remaining paired physical Windows trials were skipped. Physical
presentation, staged hardware decoding, hardware encoding including
Quick Sync, AMF and NVENC, and Windows performance remain unverified.

Linux and Windows share script bindings, show and timeline composition,
Vulkan admission and H.264 frame preparation. The Windows CLI and DLL
still own SDL display selection and the embedding lifecycle. VA-API and
D3D11VA use their own device setup and staged transfer paths.

### Linux offscreen export

An offscreen run on Devuan 6 used an extracted Ubuntu dynamic FreeJ CLI
with private compatibility libraries, Intel ADL GT2 (`8086:46a6`), i915
and Mesa 25.0.7. It compared explicit CPU and Vulkan composition for one
native-size moving clip with audio at 60 fps. Each size used a separate
60-frame warmup and three alternating pairs of fresh 600-frame lossless
FFV1 exports. Process wall time includes load, readback, drain, mux and
exit. Decoded pixels, PCM and packet timing matched within each pair.
The compositor used a 512 MiB payload budget for this run.

| Canvas | CPU median wall time | Vulkan median wall time | Reduction across pairs |
| --- | ---: | ---: | ---: |
| 1920 × 1080 | 22.27 s | 16.53 s | 24.06–25.76% |
| 3840 × 2160 | 96.89 s | 64.17 s | 30.90–33.77% |

Offscreen correctness checks on that adapter also exercised mixed
CPU/Vulkan layers, explicit native effects and picture fades, staged NV12
readback and VA-API H.264. The timings above apply only to the single-layer
FFV1 export. Display, mixed-layer performance and automatic qualification
require their own measurements.

## Local software matrix

The local Linux x86-64 trial uses independent SDL3/Lavapipe and Chromium/
SwiftShader runs. It compares moving multilayer, a single opaque source,
repeated SVG placement, procedural effects, a CPU filter barrier and
deliberate writer pressure. The shared 320 × 192 solid is exactly straight
RGBA8 on both APIs. The 320 × 192 procedural chain measures six offscreen
draws before fusion and four with fusion on each API. Compare runs only
within the same backend, inputs, quality, resolution, rate and output mode.

The collectors run separate pixel-validation passes, then alternate two
diagnostic repetitions with three warmup and eight measured frames by
default. Preview and combined output run at 30 and 60 Hz. Indexed export
runs uncapped with the same scene ticks. The writer-pressure sink introduces
an ordered delay to reveal debt and misses. Encoding and disk throughput
belong to the separate recording replay. The browser package's
`examples/delivery.html` provides a
bounded sequence for that replay. Native indexed recording and monitor
commands are in [native profiles](native-profiles.md#indexed-delivery-from-an-install).

To repeat the native matrix, use a Release compatibility build with SDL3,
`FREEJ_GPU=ON`, `FREEJ_GPU_VULKAN=ON` and `FREEJ_GPU_EFFECTS=ON`. Export
`FREEJ_GPU_TEST_ICD` with the absolute path to the local Lavapipe ICD manifest,
and use the compatibility build's runtime library paths.

```sh
python3 -B tests/gpu/matrix-native.py --driver BUILD/tests/gpu-rollout-driver \
  --plugin BUILD/tests/libgpu-rollout-effect.so --commit "$(git rev-parse HEAD)" \
  --output /absolute/path/native-matrix
```

A bundled frei0r profile uses `--plugin builtin`. The collector starts a
private Xvfb at 4000 × 2300, retains the actual probe and frame receipts,
and writes `runs.json`, `checks.json` and `report.json`. It includes 1080p
and 4K probes. Native offscreen Vulkan export and the explicit Picture
presentation-only control have unsupported rows. At 4K, actual SDL
CPU-window fallback is separate from completed Vulkan presents.

Build the site with the final package assets under `/freej/`. To collect
the packaged browser matrix on the local software driver, run:

```sh
FREEJ_BROWSER_MATRIX=/absolute/path/browser-runs.json \
  FREEJ_BROWSER_MATRIX_COMMIT="$(git rev-parse HEAD)" \
  node website/live/tests/browser.mjs SITE_DIRECTORY /freej/ --webgl-required
python3 -B tests/gpu/matrix.py /absolute/path/browser-runs.json \
  /absolute/path/browser-report.json
```

The test harness supplies SwiftShader and verifies real WebGL calls and
fence completion. The presentation-only and unfused controls modify
only their test-served worker variants. Browser GPU display and CPU
writer-only results retain the requested selection and observed work
separately. Browser HD rows use admitted logical extents. Recording with
preview can observe a final GPU texture; preview-only validation reads
the canvas in the separate correctness pass. The report retains service,
completion and release-to-completion tails, misses, transfers, repetition
ranges and memory bases. Native process CPU includes software-driver
workers. Chromium process CPU covers the invocation. Per-frame browser
CPU time is unknown. Host RSS, WASM linear memory and tracked device
textures describe different quantities. Driver-private memory, power and
physical scanout remain unknown.

| Stage | Local alignment and remaining boundary |
|---|---|
| Presentation | The worker can present a WASI-produced frame with an upload and a WebGL draw. The native CPU-presentation control keeps raster and composition on CPU. Probe draws never count as scene work. |
| Composition and effects | Resident integer operations preserve byte semantics. Count submitted composition, transition, source, spatial and color work independently. Native Picture and WebGL retain eligible inputs and fuse eligible color runs. Arbitrary frei0r callbacks and CPU barriers retain script order. |
| SVG and vectors | Reuse a retained SVG raster and its upload across placement changes. SVG edits and general Cairo rasterization remain CPU work. HD excludes these and arbitrary frei0r. |
| Movies and recording | Owned NV12 staging, canvas observation and upload reuse have their own counters. Canvas draws grant no decoder, foreign-image import or encoder capability. Writer-only CPU export and GPU display are separate claims. |
| Size and platform | Admission uses the existing payload budgets. Static builds use CPU composition. Windows supports [Vulkan timeline composition](windows.md#use-vulkan-or-direct3d) and Direct3D display. Metal and Direct3D shader files remain validation assets. Browser WebGPU and native hardware acceleration on untested adapters remain outside the verified matrix. |

### Local handoff to physical benchmarking

Retain the exact source revision, installed executable, package manifest,
worker and WASM hashes, shader and provider identities, raw run receipts,
correctness captures, software report and the native/Node/browser test
results together. Start L16 from that inventory when a local physical
adapter is available. Bind probe, drawing and completion independently
on each API, and record operating conditions and matched input/provider
fingerprints before collection. Use the physical qualification counts and
thresholds below. Software, browser requests, SDL submission and a visible
canvas establish no physical completion or scanout metric. The software
matrix leaves automatic eligibility empty.

On Windows, the browser runner can verify an installed web package on a
hardware ANGLE D3D11 worker. Point it at a site directory containing the
`freej-live` package and supply the manifest digest from the original build.
Use a private working directory and an existing Edge or Chromium executable.

```powershell
$env:CHROME_BIN = '<browser executable>'
$env:FREEJ_BROWSER_MATRIX = '<new private path>/physical-identity.json'
$env:FREEJ_BROWSER_MATRIX_COMMIT = '<full source commit used for packaging>'
$env:FREEJ_BROWSER_PACKAGE_SHA256 = '<expected SHA-256 of deployment.json>'
$env:FREEJ_BROWSER_PHYSICAL_IDENTITY = '1'
node website/live/tests/browser.mjs '<site directory>' /freej/ --webgl-required
```

The runner verifies every manifest asset and matches the active browser GPU to
the probe draw, workload draw and signalled fence on the worker's context.
The single-layer and procedural scenes compare against exact CPU pixels.
Recovery tests cover context loss before upload, between passes and before
publication, plus draw failure and fence timeout. Keep the receipt and host
power observations private. In this headless route, the worker transfers a
bitmap and the consumer draws it into an offscreen canvas. Physical display
refresh and scanout remain unknown. Native Vulkan requires a separate
GPU-enabled FreeJ install.

After identity and recovery verification, use a fresh shell with the same
browser, site tree, commit and package manifest digest to collect matched
physical trials. List the shared software and physical cohort inventory
from the repository root.

```powershell
node --input-type=module -e "import { browserMatrixCohorts } from './website/live/tests/browser-matrix.mjs'; console.table(browserMatrixCohorts)"
$env:FREEJ_BROWSER_PHYSICAL_TRIAL = '<cohort index>'
$env:FREEJ_BROWSER_MATRIX = '<new private path>/cohort.json.gz'
$collectionArchive = '<archive containing the collector and deployed site>'
$archiveSha = (Get-FileHash -LiteralPath $collectionArchive).Hash.ToLowerInvariant()
Add-Type -AssemblyName System.Windows.Forms
$powerStart = [string][System.Windows.Forms.SystemInformation]::PowerStatus.PowerLineStatus
$startedAt = [DateTime]::UtcNow.ToString('o')
node website/live/tests/browser.mjs '<site directory>' /freej/ --webgl-required
$runExit = $LASTEXITCODE
[ordered]@{
    cohort = [int]$env:FREEJ_BROWSER_PHYSICAL_TRIAL
    exit = $runExit
    started_at = $startedAt
    completed_at = [DateTime]::UtcNow.ToString('o')
    os_build = [System.Environment]::OSVersion.Version.Build
    session = (Get-Process -Id $PID).SessionId
    power_start = $powerStart
    power_end = [string][System.Windows.Forms.SystemInformation]::PowerStatus.PowerLineStatus
    refresh_hz = $null
    archive_sha256 = $archiveSha
} | ConvertTo-Json -Compress | Set-Content -Encoding Ascii '<new private path>/host.json'
```

Run cohorts serially. Each output file has three repetitions in alternating
order. Each timed run has 60 warmup frames and 600 measured frames. Retain the
power and display observations around each cohort. Resume at the next cohort
with a verified completed receipt, or rerun an interrupted cohort to a fresh
path. Paced preview and combined output retain separate release-to-completion
and service timings. Indexed export runs uncapped and follows the CPU writer
route even when WebGL is requested. The browser reports whole-invocation
process CPU alongside per-frame WASM or HD host payload and tracked texture
bytes. These device payloads and process CPU timings cover different scopes.
The browser's monotonic clock measures service, elapsed time and completion
relative to the scheduled release. The measured phase resets the warmup
epoch. Elapsed time and release-to-completion differ by the frame's scheduled
offset within each phase, within one nanosecond of rounding. Fence wait time
includes the browser's completion polling. GPU execution time, physical
display refresh and scanout remain unknown.

The collector writes four indexed RGBA validation frames for each CPU and
forced-GPU writer lane to the adjacent `.rgba` directory. Run the FFV1 verifier
with the matching browser matrix receipt and the SDK FFmpeg tools. It encodes
both streams, decodes them to RGBA and checks the frame hashes, frame counts
and timestamps at container precision outside the timed run.

```sh
python3 -B tests/gpu/browser-trial-receipts.py cohort.json.gz host.json checked.json \
  --worker SITE_DIRECTORY/freej-live/worker.mjs
python3 -B tests/gpu/browser-ffv1.py cohort.json.gz ffv1.json \
  --ffmpeg "$SDK_BIN/ffmpeg" --ffprobe "$SDK_BIN/ffprobe"
```

### Physical browser decision table, version 1

The 54 cohorts share the WebGL 2 backend, Intel Iris Xe device class, ANGLE
D3D11, Edge 159.0.4402.78, Intel driver 32.0.101.7088 and exact RGBA8 quality.
Across 972 headless runs, 583,200 measured frames included 259,200
signalled GPU completions and 828,000 draws. Preview incurred zero downloads
and no timed frames fell back. Combined GPU recording read back its owned
pixels. Indexed export used the CPU writer path. All 36 writer cohorts passed
the four-frame FFV1 round trip for both requested modes.

Each cell is one cohort, ordered left to right within its index range. It
reports the percentage change in median p95 completion time when WebGL 2 was
requested relative to CPU. Negative values mean shorter completion times.
The rates are scene ticks per second. Both export selections timed the CPU
writer, so their differences describe CPU runs.

| Cohorts | Workload and resolution | Preview 30 | Preview 60 | Export 30 | Export 60 | Combined 30 | Combined 60 |
|---|---|---:|---:|---:|---:|---:|---:|
| 0–5 | Single layer, 320 × 192 | +541.2% | +444.4% | 0.0% | 0.0% | +425.0% | +447.4% |
| 6–11 | Moving multilayer, 320 × 192 | +117.5% | +98.2% | +17.1% | −42.5% | +88.1% | +112.5% |
| 12–17 | SVG placement, 320 × 192 | +231.6% | +180.6% | −5.9% | 0.0% | +276.9% | +197.4% |
| 18–23 | Procedural effects, 320 × 192 | +189.1% | +150.0% | −4.5% | 0.0% | +216.7% | +354.2% |
| 24–29 | CPU filter barrier, 320 × 192 | +275.8% | +229.0% | 0.0% | 0.0% | +328.6% | +225.7% |
| 30–35 | Writer pressure, 320 × 192 | +384.6% | +108.2% | +1.2% | −0.4% | +28.2% | +20.9% |
| 36–41 | Moving multilayer, 640 × 480 | +5.6% | −16.5% | −3.9% | +21.4% | +15.1% | −6.0% |
| 42–47 | Single layer, 1280 × 720 | +58.0% | +49.3% | +4.9% | +7.6% | +91.4% | +109.1% |
| 48–53 | Procedural effects, 1920 × 1080 | −63.6% | −66.9% | −4.7% | +3.0% | −52.1% | −47.5% |

Zero cohorts qualify for automatic selection. All 54 lack physical display
refresh, per-frame CPU time and verified host RSS stability. Scanout and GPU
execution time also remain unobserved. Each workload needs its own complete
measurement and benefit evidence under the thresholds below. The single-layer
control retains its 5% regression limit.

| Affected cohorts | Additional evidence or exclusion |
|---|---|
| Every export column | CPU writer path in both requested modes |
| 0–35 | Matched controls are ineligible. In preview and combined, the single-layer control exceeded the 5% regression limit. |
| 36–41 | Same-resolution single-layer control unavailable |
| 42–47 | Same-resolution moving multilayer control unavailable |
| 48–53 | Both same-resolution controls unavailable |
| 5, 6, 7, 10, 34, 35, 47 | Forced GPU added completion misses in at least one repetition |
| 36, 40, 41 | Forced GPU p95 comparisons disagreed across repetitions |
| 38–40, 49 | Possible observer or transport overhead |
| All except 2, 3, 14, 20, 21, 38, 39 | CPU versus forced WebGL 2 lacks 50 process CPU observations across 47 cohorts (26 CPU, 24 forced WebGL 2) |
| All except 3 | Across all six modes, 111 process CPU observations are missing across 53 cohorts |

Across all controls, 102 mode/cohort comparisons disagreed in p95 direction.
The Windows machine used for these historical browser trials had no
GPU-enabled FreeJ installation at the time. This table covers the browser
route. The later [Linux offscreen export results](#linux-offscreen-export)
cover native Vulkan file delivery separately.

To reproduce the table, build a private JSON inventory with a `receipts` list.
Each entry has a zero-based `index`, `raw` and `host` file references, and
an `ffv1` file reference for writer cohorts. A reference records `path`,
`bytes` and `sha256`. Record possible observer or transport overhead as
an index list under `potentially_affected_cohorts` in a separate JSON file.
Supply the matching deployed worker and physical identity/recovery receipt.
The evaluator verifies the source receipts and recomputes timing and coverage
from their samples. Write the full diagnostics to a private output directory.

```sh
python3 -B tests/gpu/browser-qualification.py inventory.json "$PRIVATE_OUTPUT/decision-table.json" \
  --worker SITE_DIRECTORY/freej-live/worker.mjs --recovery physical-identity.json \
  --observations observer-notes.json
```

## Automatic eligibility

This release ships zero automatic GPU routes. Of the 54 measured headless
browser cohorts, all lack physical refresh and per-frame CPU observations and
verified host memory stability. The browser results above
record additional exclusions for export, incomplete controls, deadline misses
and inconsistent repetitions. The measured Windows browser route supplies no
native Vulkan result. Native Vulkan's software checks establish exact output
and recovery. The [Linux offscreen export results](#linux-offscreen-export)
measure file delivery on one physical adapter. Native display performance
still requires the qualification measurements below.

An explicit WebGL 2 or Vulkan request remains available on supported builds.
The Linux and browser `auto` paths use CPU after capability discovery.
Browser `renderer: 'cpu'` and native `--gpu=off` select CPU composition.
SDL presentation follows the platform's display policy. Reference exports
use CPU by default. Eligible saved
timelines can opt into Vulkan composition before encoding. Static builds use CPU.
On Windows, [display selection](windows.md#use-vulkan-or-direct3d) is separate
from composition. The selector uses local evidence and bounded
reason codes. It does not collect fingerprints or run a benchmark at startup.

A reviewed native row must match the backend, device model and driver version,
require SDL's hardware-only adapter selection and pass draw validation. The
newly attached device is checked again. A frozen workload must match the
measured dimensions and feature combination. Resize, graph feature changes
and additional outputs need their own coverage. A preview-only browser report
has no eligibility for combined preview and recording. Browser report analysis
is offline, and the worker accepts no report payload.

Test fixtures that admit an automatic route verify same-frame CPU recovery
and retirement for the affected native viewport or browser worker. New sessions
run selection again. Forced browser WebGL can resume after restoration.
Forced Vulkan device failures remain visible.

Reviewed class data must contain at least 60 warmup and 600 measured frames in
three matched repetitions. All pixel/recovery gates must pass, display-only
downloads must be zero, memory must be stable and deadline misses must not
increase. The moving multilayer workload must reduce median CPU time by at
least 15% **or** p95 completion time by at least 10%. The single-layer control
must not regress p95 completion by more than 5%. Exact boundaries are included;
unknown, incomplete or noisy results remain explicit opt-in. Test qualification
records are passed only to the isolated matrix evaluator and are never shipped.
Records also require retained physical hardware provenance and measured GPU
frames, draws and presents covering every moving-workload sample, with no CPU
fallback frames. Warmup activity and software results cannot satisfy these gates.

The available Debian x86_64 software measurements establish no eligible class:
forced p95 completion regressed all twelve scene/size pairs. Only 1080p single,
tiles and history had measured GPU draws; the other forced workloads performed
CPU composition, including all 4K cases. Vulkan stress payload/RSS medians were
stable, while CPU/auto showed small resident growth requiring investigation
before qualification. That software matrix supplies no physical display
result on either x86_64 or ARM64.

## Plan B native acceptance lane

This is a future runbook requiring explicit authorization for the named native
host, display, test inputs, collection tools and any remote session. Publishing
the procedure does not authorize collection. The current correctness work
neither runs this lane nor changes any requirement above. The shipped automatic
qualification table remains empty. A passing proposed report still needs
independent review; it cannot change runtime eligibility by itself.

Windows timeline playback supports explicit Vulkan composition. Use
`--timings` for timeline draws and `--gpu-info` for the display probe.
With explicit Vulkan, an eligible standalone show can composite and
present clear frames on one device. The Windows indexed export and DLL
frame callbacks still produce CPU-composed pixels. Keep timeline,
standalone live display and indexed delivery as separate measurements.

### Freeze the native run before measuring

1. Obtain the explicit host/test authorization and an already prepared native
   build. Identify the installed executable by its full path, SHA-256, producer
   commit and build receipt, architecture and profile. Save the SDK/compiler,
   engine, bundled and DLL effect identities and installed provenance. A source
   checkout SHA alone does not identify the installed executable. Unknown
   installed revision, provider or private input blocks a comparison claim.
2. Record Windows version/build, physical display and actual refresh, drawable
   dimensions, desktop scaling, present mode/VSync, power source and power mode.
   Record the adapter class, stable adapter identity, backend, device name and
   driver name/version. Bind probe, attached device, drawing and completion
   observations to that same identity; reject software, unknown or mixed
   adapters/drivers. Run exclusively, without a concurrent build or benchmark.
3. Keep private captures, archive, generated shows, luma maps and all evidence
   outside Git. Pin every script/media byte and the intended baseline/candidate
   executable pair independently before collection. Each variant keeps its
   own fixed executable identity across repetitions. Use matching full-quality
   geometry, resolution, source dimensions, effects, glow passes, opacity,
   alpha convention, layer order, input hashes and animation clock. Reduced
   Play and the separately adapted Linux control are different cohorts.
4. Verify the installed native suite, help, script output, off/auto/unsupported
   selection and orderly cancellation first. Clear software-only overrides
   `VK_DRIVER_FILES`, `VK_ICD_FILENAMES` and `FREEJ_GPU_TEST_ICD` only in the
   authorized child environment. Require hardware-only adapter selection and
   an actual draw receipt. Preserve failures and driver validation availability.
   Do not add a driver, device, budget exception or dependency to make a run pass.

The operator may use the Windows guide's registry lookup to resolve `$freej`.
The following is identity preflight only, after authorization, in PowerShell
with an operator-supplied new result directory. It does not collect timings:

```powershell
$result = 'C:\Evidence\new-plan-b-run'
New-Item -ItemType Directory -Path $result -ErrorAction Stop
Get-FileHash -Algorithm SHA256 -LiteralPath $freej |
    Format-List | Out-File "$result\installed-executable.txt"
& $freej --help > "$result\help.txt"
if ($LASTEXITCODE -ne 0) { throw 'Installed help failed' }
& $freej --gpu-info > "$result\gpu.stdout" 2> "$result\gpu.stderr"
if ($LASTEXITCODE -ne 0) { throw 'Installed GPU preflight failed' }
```

Manually reconcile those receipts with installed provenance and the physical
display/device record. A successful command is insufficient when it reports
CPU fallback or an unverified draw. This runbook introduces no fictional
Plan B benchmark switch. The current CLI's buffered CPU observations alone
cannot supply per-frame GPU completion, driver memory or physical scanout.
Missing collection capability leaves that lane unavailable until separately
implemented and reviewed.

### Keep the experiment lanes distinct

| Lane | Required comparison and retained evidence |
|---|---|
| Existing native qualification | Run the unchanged moving multilayer, single-layer control, size, mixed-effect, recovery and two-output gates above. The Plan B show does not replace them. |
| Matched CPU changes | Pair the exact earlier and candidate native builds at the same full-quality inputs and pacing policy. Isolate deadline versus explicit legacy pacing, ordinary versus eligible still handling, and eager versus clear-first drawing where separately reviewed controls exist. Current Windows still archives remain unaudited; do not label them cached. |
| Presentation only | Retain CPU raster/filter/composition work, count the completed-canvas upload and actual presents. Record device composition and vector acceleration in their own lanes. |
| Composition / vectors / effects | Treat eligible clear-frame live composition as its own path. Admit vector or effect acceleration separately when implemented, bounded and exact recovery is available. Preserve retained inputs for CPU fallback without rerunning JS or stateful effects. |
| Combined | Use the same quality, inputs, clock and physical device as the individual lanes. Include all uploads, temporary targets, source generations, synchronization and fallback reasons. No attribution from unrelated machines. |
| Pixel validation | Compare separately at matched native sample times against independently retained CPU frames. Preserve all 300/600 frame indices, cue sheets, native absolute differences, maximum/mean channel errors, counts and worst coordinates. No validation download belongs in display measurements. |
| Paced display / uncapped throughput / completion | Separate cohorts. Service time excludes intentional wait; release-to-return and release-to-completion include debt. Completion uses a real resource drain without readback. A present return cannot stand for completion or scanout. |

CPU and offline parity remain exact. A future vector-only comparison may allow
at most one 8-bit channel step on a one-pixel antialias boundary mask computed
independently from CPU geometry before the candidate comparison. Retain the
mask and its hash. This allowance never covers interiors, alpha convention,
filters, edge displacement, placement, opacity, border rows, layer order or
clock/choreography differences. Record all changed coordinates/channels and
reject any difference outside that predeclared limit. No such tolerance is
used to excuse a current CPU mismatch.

For every measurement run require at least **60 completed warmup frames and
600 measured frames**, with **three alternating repetitions**. Use the existing
off/Vulkan/auto order for its collector, retain the actual order and pair both
sides of each repetition. A separate baseline/candidate CPU experiment likewise
alternates its pair and declares that order before collection. Match the clock,
cadence, input/provider hashes, warmup and complete sample inventory. Reset
warmup debt before measurement. Reject dropped, duplicated or missing records,
partial warmup, clock mixing and noisy cohorts; never discard slow samples.

Require per-measured-frame IDs and correlated CPU preparation/submit, completion,
sync, upload/download, draw, present and fallback counters. Measured GPU frames
must equal `samples * repetitions`; draws and presents must each cover at least
that many measured frames, with **zero CPU fallback frames**. Warmup activity
cannot satisfy measured counters. Require zero display downloads and stable
host RSS and device payload across matching phases after warmup. A high-water
RSS number alone is not stability evidence. Count driver memory separately when
available; retain it as unknown otherwise. Required missing counters or unknown
memory stability reject a benefit/eligibility claim.

### Report admission and exact boundaries

Retain raw samples and hashes, installed/source/build/provider identities,
device/display/power receipts, per-frame counter coverage, pixel/recovery
results, memory series, order and all failures. Report p50/p95/p99 using the
existing nearest-rank method, median and range across repetitions, CPU service,
release-to-return/completion, missed deadlines and whole-show results separately.
These are future required measurements; none are supplied by the local
correctness matrix.

| Requirement | Accept a complete matched report only when |
|---|---|
| Physical provenance | Exact installed revision/build and input/provider pair; physical display refresh/power known; probe, attachment, measured draw and completion device/backend/driver match; no software/unknown/mixed device |
| Inventory | At least 60 warmup, 600 measured frames per run, three alternating repetitions; no missing/dropped records or partial warmup; same quality and clock |
| Correctness and recovery | Full native pixel and independent-baseline gates pass; bounded whole-frame fallback/recovery passes; no JS/effect reevaluation |
| GPU work | Actual draws, presents and completion receipts cover measured frames; zero measured fallback and zero display downloads; no missing required counters |
| Memory and deadlines | Stable memory evidence; candidate completion misses do not exceed baseline misses; unknown/noisy observations reject admission |
| Benefit | Moving multilayer median CPU reduction at least **15% OR** p95 completion reduction at least **10%** |
| Control | Single-layer p95 completion regression at most **5%** |

Boundaries are inclusive. With positive integer synthetic reference values of
100, CPU 85 passes the 15% boundary, completion 90 passes the 10% boundary,
and control 105 passes the 5% boundary. CPU 86 and completion 91 together fail;
control 106 fails even if the moving workload improves. An unchanged miss count
passes; one extra miss fails. Test these only as protocol fixtures on a
correctness host, never as measured hardware. Also reject software/unknown or
mixed devices, unknown revision/refresh/power, missing counters, zero draws,
fallback, short/partial warmup, 599 samples, two repetitions, unmatched inputs
or clocks, failed pixels/recovery, unstable memory and noisy data. Passing a
synthetic protocol fixture establishes no hardware result or runtime class.

### Whole-show check and next experiment

Time each complete unmodified ten-second show separately from the warmed
qualification cohorts. At 1920 × 1200, retain exactly 300 steps at 30 Hz and
600 at 60 Hz, including all original geometry and glow passes, the 27/37-pixel
terminal margins, sample-indexed choreography and independent native pixel
checkpoints. Record setup separately and measure first release through final
completion/presentation with the actual clock and missed deadlines disclosed.
Use the Windows guide's initial 9.9–10.5-second simple-cadence window only for
that declared sanity check; it does not prove smooth full-quality playback.
Choose any full-show tolerance before collection and retain the actual result.
A 300-frame ten-second show at 30 Hz is not a 600-frame qualification run.
Do not extend or simplify its choreography to fill a benchmark quota.

Check 720p and 1080p at 60/120 Hz as separate target cohorts. Retain 1440p/4K
unfiltered controls separately: filter dimensions above 2048 are unsupported,
not an excuse to resize the full-filter show. Sustained 60 Hz at 1920 × 1200,
p95 near 16.67 ms and accurate ten-second choreography remain **unverified
targets** until matching physical evidence exists. No automatic class is added
by this runbook.

Remaining work includes full Cairo path/gradient rasterization, straight-alpha
conversion, frame publication copies, CPU composition/presentation, queue and
completion accounting, source upload traffic and the conservative device/CPU
recovery budgets. Fewer copies do not identify their elapsed costs. The next
discriminating experiment, after explicit authorization and installed native
CPU verification, is a matched full-quality CPU baseline/candidate run with
deadline versus legacy isolated first. Preserve native pixels and measure the
remaining work budget, actual completion and whole-show duration. Only after
those costs and a real SDL integration are established should present-only,
composition and vector device lanes be considered separately.
