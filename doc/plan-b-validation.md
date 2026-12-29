# Plan B evidence and reproducibility

The accepted CPU changes preserve the tested Linux indexed exports and portable
Windows drawing pixels. Live Windows playback, SDL device composition, device
vectors and performance remain unverified. No FPS, CPU time, completion latency
or hardware benefit is inferred from the counts below. The preferred sustained
60 Hz and accurate ten-second live show remain targets.

This report covers source through
`93d2035793c4f1d6afe3ab7f1ff4aeb4fd70d096`, after the pacing, audited still reuse
and clear-first drawing changes. The validation host is Linux x86_64 with the
existing Release static-musl SDK. It uses dummy SDL video/audio and indexed
offline clocks. Its installed CLI SHA-256 is
`ffd46f4d325f04e1dce7bc686b4d641f97832f76550e375b6eae53c85232a84c`.
That digest identifies these bytes, rather than a portable release identifier.

The original desktop and installed Windows revision were unavailable. The
supplied launcher Play mode reduces the workload and uses a different clock;
its observations cannot establish full-quality playback. The literal show and
the Linux adapter below remain separate inputs. No captured desktop, supplied
script or local evidence bundle belongs in the source distribution.

## Status and comparison scope

### Which changes apply on Linux?

Linux reuses eligible still-filter results with the [audited x86_64 musl
bundle](frei0r-still-audit.md). Both native hosts support frame diagnostics.
The two Windows changes address differences between the hosts.

- Linux already skips the initial canvas copy when the first drawing command
  clears the entire canvas. `CairoLayer::publish_drawing` still copies the
  finished result into the published surface. The Windows change skips the
  initial copy under the same condition.
- Linux already accounts for elapsed work in `FPS::calc_at`. Windows live
  `run(0)` now uses absolute deadlines. The scheduler uses standard C++ and
  the host waits through SDL. Neither optimization depends on Win32 APIs
  or a GPU. A Linux timing comparison would need to measure live frame
  intervals and overruns separately from indexed exports.

### Results

“Tested” means the stated correctness or operation-count lane. “Experimental”
means existing opt-in functionality outside this installed profile. “Proposed”
means design only. “Unavailable” means the required run was not performed.
All performance columns are deliberately unmeasured.

| Lane | Status and supported result | FPS / CPU / p95 / p99 / RSS / GPU cost |
|---|---|---|
| Original CPU reference | Tested: recovered Linux SRCALPHA/ID-adapted show, native 1920 × 1200, 300 + 600 indexed frames | Unmeasured |
| Windows deadline pacing alone | Tested: deterministic portable scheduler and CLI controls, including remaining work budget, overruns and legacy mode; native display unavailable | Unmeasured |
| Audited Linux still effects alone | Tested: exact Sobel/invert0r oracles, one computation for an unchanged admitted generation, temporal/provider/invalidation controls; current Windows archives excluded | Unmeasured |
| Windows clear-first drawing alone | Tested: 24 cue frames match eager-copy control; 300/600 callbacks avoid 300/600 old-surface copies; raster and conversion remain | Unmeasured |
| Combined delivered CPU source | Tested: fresh installed Linux 300 + 600 exports match the recovered reference; portable Windows cues remain a separate host | Unmeasured |
| Present-only | Experimental in GPU-capable native builds; unavailable for Plan B in this strict static install and Windows-lite | Unmeasured |
| Device composition | Proposed Plan B ownership/admission design; current integration and display parity unavailable | Unmeasured |
| Device vectors | Proposed separate Cairo parity and atomic publication gate; no implementation | Unmeasured |
| Device effects | Proposed equivalence gates; existing shaders do not replace frei0r by name | Unmeasured |
| Combined device path | Proposed; no matched show, physical completion or display run | Unmeasured |

Linux still reuse does not accelerate the Windows plugin path. Linux exports do
not exercise Windows deadline pacing or its scratch optimization. The combined
row is a regression result for the delivered source, not a simultaneous
measurement of three optimizations on one host. No result from another machine
is used for attribution.

| Indexed correctness lane | Size and cadence | Executed coverage / limits |
|---|---|---|
| Full adapted show | 1920 × 1200, 30 and 60 samples/s | 300 and 600 FFV1 frames, ten-second exclusive endpoint; all 900 decoded hashes match recovered reference; all 300 common times exact |
| Full-show cues | Same | 12 cues per cadence; paired contact sheets and absolute differences exact; terminal 27 top / 37 bottom full-width rows |
| Independent controls | 1280 × 720, 1920 × 1080, 1920 × 1200; 30, 60 and 120 samples/s | Twelve controls per size/cadence, three samples each; the scene index, not wall time, defines each sample |
| Separate high-resolution controls | 2560 × 1440 and 3840 × 2160; 30, 60 and 120 samples/s | Nine unfiltered controls per size/cadence; three filter controls per size/cadence explicitly unsupported |
| Native live cadence | All target sizes/rates | Unavailable; an indexed export does not establish a display refresh or deadline |

The 30 Hz control matrix has 54 passed and six unsupported cells. The additional
60/120 matrices have 108 passed and twelve unsupported cells. Each executable
cell has exactly three frames at its native dimensions. Matching decoded RGBA
hashes against the same three 30 Hz scene indices establish byte equality, with
maximum and mean absolute channel error zero, zero differing channels/pixels,
zero outside the exact limit and no worst coordinate. This does not compare
different animation timestamps. At 120 Hz, three samples occupy 1/40 second;
these controls are not full shows or warmup/measurement cohorts.

Full-show comparisons use exact decoded pixels: maximum error zero, mean
absolute error zero, zero outside-limit channels and worst coordinate absent.
FFV1 `bgr0` stores opaque RGB; decoded alpha is opaque fill, not proof of hidden
source alpha. Separate alpha/padded-pitch and drawing tests cover those source
semantics. No GPU antialiasing tolerance was used. A future vector proposal may
allow one code step only on a precomputed one-pixel CPU boundary mask; interiors,
filters, placement and opacity stay exact.

Matched operation counts further separate the delivered mechanisms. All 54
executable 30 Hz control cells match the recovered pre-cache matrix in script,
media, provider metadata and decoded pixels. The table shows selected native
1920 × 1200 cells; they are three-sample controls rather than full-show costs.

| Observed scope or payload | Before | After | Evidence boundary |
|---|---:|---:|---|
| Linux still-Sobel filter dispatches | 3 | 1 | Same admitted immutable source generation |
| Linux still-Sobel pack scopes | 3 | 2 | Includes initial plugin packing and private result copy; publication still copies |
| Linux changing-input filter dispatches | 3 | 3 | Mutable source remains ordinary execution |
| Linux moving-path raster scopes / conversions | 609 / 3 | 609 / 3 | No Cairo raster removal follows from still reuse |
| Portable Windows full-show scratch copies, 30 Hz | 300 | 0 | 300 callbacks, eager versus clear-first source |
| Portable Windows full-show copied payload, 30 Hz | 2,764,800,000 bytes | 0 | Payload counter, not measured memory traffic |
| Portable Windows full-show scratch copies, 60 Hz | 600 | 0 | 600 callbacks, eager versus clear-first source |
| Portable Windows full-show copied payload, 60 Hz | 5,529,600,000 bytes | 0 | No elapsed-time inference |
| Portable Windows full-show strokes, 30 / 60 Hz | 29,472 / 58,913 | 29,472 / 58,913 | Original geometry retained |
| Portable Windows full-show radial gradients, 30 / 60 Hz | 10,386 / 20,765 | 10,386 / 20,765 | Construction/raster work remains |

The paired Windows diagnostic executable is byte-identical to the current
portable driver. No `src` or `tests` files changed between its accepted L6 and
the source revision above. The original observation time is retained; this
identity check does not turn it into a new native Windows run.

## Where work and ownership remain

```mermaid
flowchart LR
  subgraph Linux
    LJ[Linux JS drawing] --> LC[Linux private Cairo scratch and atomic publish]
    LC --> LX[Linux straight-alpha conversion]
    LI[Private immutable Linux still] --> LE[Audited reuse or ordinary Linux filter]
    LE --> LF[Owned FrameStore publication]
    LX --> LM[Linux CPU mixer]
    LF --> LM
    LM --> LO[Linux indexed writer or SDL presentation]
  end
  subgraph Windows
    WJ[Windows JS drawing] --> WC[Windows first-op scratch and atomic publish]
    WC --> WX[Windows full straight-alpha conversion]
    WI[Windows still or dynamic source] --> WE[Ordinary Windows FilterChain]
    WX --> WE
    WE --> WM[Windows CPU mixer]
    WM --> WO[Windows indexed lossless writer]
    WM --> WP[Windows SDL surface presentation]
    WP --> WW[Live single step: remaining deadline wait]
  end
```

First-clear scratch avoids the old-surface copy; it does not eliminate allocation,
Cairo strokes, fills, gradients or full conversion. Still reuse retains an
owned result under a 64 MiB process-wide payload LRU and still copies each
publication. Its archive and canonical registry identity are restricted by the
[audit](frei0r-still-audit.md). Source exposure, mutation, replacement, detach,
unknown providers and allocation refusal retain the ordinary path. Counters
describe selected payload operations, not global allocation or memory-bus load.

```mermaid
flowchart LR
  F[Frozen post-effect leases and CPU clear or seed history] --> A{Whole-frame admission and recovery reservation}
  V[Retained native vector values and painter state] --> A
  A -->|supported and bounded| U[Upload changed generations and record vector paint and finalization]
  U --> T[Private same-device sampled targets]
  T --> H[Pending composition target]
  H --> S[Submit and fence]
  S --> P[Presentation]
  S --> R[Retire after completion and consumer release]
  A -->|unsupported or CPU consumer| C[CPU replay from frozen inputs and retained vector tape]
  U -->|recording or upload failure| C
  S -->|failure| C
```

The second diagram is proposed Plan B integration. It requires no repeated JS
or stateful effect execution and no display download. Admission validates the
complete frame, native vector tape, painter state, source generations, formats,
device budget and bounded CPU recovery reservation before any GPU recording,
upload or target work. Unsupported work uses the retained CPU leases and tape;
recovery never reevaluates the callback. Failure to reserve recovery for an
already evaluated tick propagates an error while preserving the previous valid
revision, rather than reporting stale pixels as a successful frame. The current
64 MiB device pool cannot hold the conservative full-resolution source/upload/target inventory.
Accumulating history, loss recovery, mixed CPU barriers and downstream consumers
still need the gates in [composition](plan-b-composition.md),
[vectors](plan-b-vectors.md), [vector parity](plan-b-vector-gate.md),
[effects](plan-b-effects.md) and [decoder scope](plan-b-decoders.md).

## Defaults, selectors and rollback

| Behavior | Default / selector | Rollback or exclusion |
|---|---|---|
| Windows live single-step pacing | Deadline by default | `--pacing=legacy` restores rounded post-work sleep for compensating scripts |
| Linux live single-step pacing | Legacy by default | `--pacing=deadline` opts into the shared clock for live `run(0)` |
| Live show recording on both hosts | Disabled | Add `--record-show NEW.mkv` before `-j` to timestamp each presented canvas |
| Indexed show export | Headless by default | `--monitor render` or `--monitor live` adds a display without changing sample indices |
| Positive durations and indexed exports | Existing behavior | The live pacing selector does not alter these clocks |
| Frame diagnostics | Disabled; `--frame-stats=NEW_FILE`, optional `--frame-stats-limit=N` before the command | Omit both flags; buffers never overwrite an existing file |
| Linux audited still reuse | Automatic only for the exact audited archive, private immutable source and single eligible zero-parameter effect | No public cache-disable selector; any unaudited archive/provider remains ordinary execution, not a benchmark substitute |
| Windows clear-first scratch | First operation chooses preparation; first whole-surface clear omits copy | No public selector; eager source is a separately built diagnostic control, not a shipping mode |
| Native GPU selection | `--gpu off` default; `--gpu auto` remains CPU for unqualified classes; explicit `--gpu vulkan` diagnostic opt-in where compiled | `--gpu off`; strict static / WASM / Windows-lite retain compiled-out CPU policy |
| Automatic hardware eligibility | Empty table | This report supplies no class or promotion |

The evidence retains its original commit IDs. After #66 was squash-merged,
the following commits in #67 had identical source trees to the originals.

| Change | Original | Rebased on master |
|---|---|---|
| Workload controls | `de18332c` | `3d6c4924` |
| Windows pacing | `465fca24` | `88e8efd4` |
| Linux still reuse | `16698790` | `ea3e5b71` |
| Windows scratch copy | `76dfd465` | `d50455b0` |
| Composition design | `aa5e83d3` | `afb403c3` |
| Vector design | `95d05b5f` | `9973f73f` |
| Validation source | `93d20357` | `ff9811f8` |

For source rollback of the CPU implementation, use a clean checkout of
the PR and revert the relevant rebased commit, then rebuild and rerun its
pixel gates. Do not emulate rollback by lowering
resolution, removing effects or changing opacity. Preserve source/SDK identities
for both sides of any later paired experiment.

## Reproduce the installed correctness lane

Use the already prepared, pinned offline SDK described in `INSTALL` and
`doc/native-profiles.md`. No download, driver selection or package provisioning
is part of these commands. Paths below are operator-supplied absolute paths;
all build, private fixture and result directories are new and outside Git.

```bash
set -euo pipefail
CHECKOUT=/absolute/path/to/reviewed/freej
SDK=/absolute/path/to/prepared/freej-release-validation
RESULT=/absolute/path/to/new/plan-b-result
mkdir "$RESULT"
BUILD="$RESULT/build"
INSTALL="$RESULT/install"
SDK_BIN="$SDK/sdk/dyne/x86_64-linux-musl/bin"
HOST_BIN=/usr/bin
export PATH="$SDK_BIN:$HOST_BIN:/bin"
export CCACHE_DIR="$RESULT/ccache"
FFMPEG="$SDK_BIN/ffmpeg"
FFPROBE="$SDK_BIN/ffprobe"
export FFMPEG FFPROBE
cd "$CHECKOUT"
git rev-parse HEAD > "$RESULT/revision.txt"
git diff --binary HEAD > "$RESULT/candidate.patch"
env -i PATH="$PATH" CCACHE_DIR="$CCACHE_DIR" LANG=C \
  cmake -S . -B "$BUILD" -G Ninja \
  -DROOT="$SDK/sdk" -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_TOOLCHAIN_FILE="$SDK/sdk/dyne/gcc-musl/settings.cmake" \
  -DFREEJ_NATIVE_PROFILE=static \
  -DFREEJ_NATIVE_SDK="$SDK/sdk/dyne/x86_64-linux-musl" \
  -DFREEJ_MOZJS_STAGE="$SDK/engine/stage" \
  -DFREEJ_FREI0R_BUNDLE="$SDK/frei0r-v4/stage" \
  -DFREEJ_WITH_BLENDER=ON -DFREEJ_WITH_LUNASVG=ON \
  -DCMAKE_EXPORT_COMPILE_COMMANDS=ON -DBUILD_TESTING=ON
cmake --build "$BUILD" --parallel 8
cmake --install "$BUILD" --prefix "$INSTALL"
sha256sum "$BUILD/src/freej" "$INSTALL/bin/freej" > "$RESULT/binaries.sha256"
"$INSTALL/bin/freej" -h > "$RESULT/help.txt"
"$INSTALL/bin/freej" edit --help > "$RESULT/edit-help.txt"
"$INSTALL/bin/freej" --gpu-info > "$RESULT/gpu.stdout" 2> "$RESULT/gpu.stderr"
python3 -B tests/gpu/policy-cli.py "$INSTALL/bin/freej" none
printf '%s\n' 'echo("L10_INSTALLED_JS_42="+(6*7));quit();' > "$RESULT/smoke.js"
set +e
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
  "$INSTALL/bin/freej" -j "$RESULT/smoke.js" \
  > "$RESULT/smoke.stdout" 2> "$RESULT/smoke.stderr"
smoke_status=$?
set -e
test "$smoke_status" -eq 1
printf '%s\n' 'L10_INSTALLED_JS_42=42' > "$RESULT/smoke.expected"
cmp "$RESULT/smoke.expected" "$RESULT/smoke.stdout"
```

The existing profile may force unsupported optional backends off; preserve the
resolved CMake cache and logs rather than assuming a requested option compiled.
The inspected static CLI reports `compiled=none`, `used=cpu`,
`reason=compiled-out` on its diagnostic stream. Explicit Vulkan is rejected
before playback. Linux help uses `-h`; the portable Windows host also supports
`--help`. A malformed Linux `--help` is not a successful help probe.
The installed JS `quit()` exits 1 on this Linux host; the exact stdout above,
rather than an assumed zero exit, is the smoke contract.

A clean-environment configure with only the SDK bin directory and `/usr/bin:/bin`
on PATH succeeded. Its compiler/SDK/engine and bundle inputs match the existing
build. The reused build points at an owned mutable copy of the bundle so that
missing-stage controls cannot rename a shared SDK input; the linked archive,
headers and metadata bytes match the original stage used by the command above.
Retain both paths and their hashes. Python, CMake, Ninja, ccache and pkg-config
are host build tools; C/C++ and native dependency archives come from the SDK.
This check is fresh configuration, not a second full build or installed release.

Run the generic independent controls without importing any private show:

```bash
mkdir "$RESULT/controls"
python3 -B tests/workload-controls.py --freej "$INSTALL/bin/freej" \
  --cairo 1 --platform Linux --ffmpeg "$FFMPEG" \
  --ffprobe "$FFPROBE" --evidence "$RESULT/controls"
PATH="$HOST_BIN:/bin:$SDK_BIN" \
  ctest --test-dir "$BUILD" --no-tests=error --output-on-failure -V \
  -R '^(reference-workload-(identity|frames)|workload-(controls-contract|attribution-contract|filter-boundary)|frame-(ledger|diagnostics)-.*|windows-live-pacing-.*|windows-drawing-.*|frei0r-still-(audit|cache)|freej-script-vector-(atomic|path)|mixer-reference|frei0r-(host-test|mixers|controls)|gpu-(configure|shader-assets|platforms-.*)|windows-show|edit-show-delivery)$' \
  --test-output-size-passed 10485760 --test-output-size-failed 10485760 \
  --output-log "$RESULT/focused.log" --output-junit "$RESULT/focused.xml" -j2
```

This CTest expression selects exactly 67 cases in the tested inventory, matching
the retained focused cases. `workload-controls-matrix` is intentionally excluded:
the installed executable's 54-cell matrix is the separate command immediately
above, not a 68th focused CTest. The registered native show/delivery fixtures
need host FFmpeg encoders absent from the SDK CLI, so their CTest PATH puts host
tools first. The installed control/full-show decoding lane explicitly uses the
SDK tools. Preserve actual tool paths, versions and hashes for both lanes;
choosing a host encoder does not change FreeJ's linked static media libraries.

The registered control runner deliberately fixes 30 Hz. This generic continuation
uses its actual report, media and checked-in scene bodies for the additional
60/120 Hz cells. It excludes unsupported filter extents before running and
compares all three decoded frame hashes to the matching 30 Hz scene indices.
The selected testing build must have the audited bundle and Cairo.

```bash
export CHECKOUT INSTALL RESULT
python3 - <<'PY'
import importlib.util, json, os, shutil, subprocess
from fractions import Fraction
from pathlib import Path
repo, install, result = [Path(os.environ[k]) for k in ('CHECKOUT','INSTALL','RESULT')]
def load(name, file):
    spec = importlib.util.spec_from_file_location(name, repo/'tests'/file)
    module = importlib.util.module_from_spec(spec); spec.loader.exec_module(module)
    return module
controls = load('target_controls', 'workload-controls.py')
frames = load('target_frames', 'reference-frames.py')
pointer = json.loads((result/'controls/latest.json').read_text())
baseline = json.loads(Path(pointer['path']).read_text())
assert baseline['status'] == 'passed'
root = result/'targets'; root.mkdir()
env = os.environ | {'SDL_VIDEODRIVER':'dummy','SDL_AUDIODRIVER':'dummy'}
rows = []
for source in baseline['cells']:
    for fps in (60,120):
        row = dict(control=source['control'], width=source['width'],
                   height=source['height'], fps=fps, status=source['status'])
        rows.append(row)
        if source['status'] == 'unsupported':
            row['reason'] = source['reason']; continue
        assert source['status'] == 'passed'
        width, height = row['width'], row['height']
        cell = root/f"{width}x{height}-{fps}-{row['control']}"; cell.mkdir()
        for name in ('base.png','overlay.png','show.js'):
            shutil.copyfile(Path(source['output']).parent/name, cell/name)
        argv = [str(install/'bin/freej'),'edit','render','--show',str(cell/'show.js'),
                '--size',str(width),str(height),'--fps',str(fps),
                '--duration',str(Fraction(3,fps)),'-o',str(cell/'output.mkv'),'--json']
        with (cell/'stdout.log').open('wb') as out, (cell/'stderr.log').open('wb') as err:
            completed = subprocess.run(argv, cwd=cell, env=env, stdout=out, stderr=err)
        row.update(command=argv, cwd=str(cell), exit=completed.returncode)
        (root/'report.json').write_text(json.dumps(rows, indent=2)+'\n')
        assert completed.returncode == 0
        row['probe'] = frames.validate_probe(
            frames.probe(cell/'output.mkv',shutil.which('ffprobe'),cell/'probe.json'),
            width,height,fps,Fraction(3,fps))
        with frames.decoded(cell/'output.mkv',shutil.which('ffmpeg'),cell/'decode.log') as proc:
            hashes = [frames.sha256(frames.read_frame(proc,width*height*4)) for i in range(3)]
        row['frame_sha256'] = hashes
        row['exact'] = hashes == source['frame_sha256']
        assert row['exact'], str(cell)
(root/'report.json').write_text(json.dumps(rows, indent=2)+'\n')
assert sum(r['status']=='passed' for r in rows) == 108
assert sum(r['status']=='unsupported' for r in rows) == 12
PY
```

The individual render commands are therefore as follows. `CELL` contains the
unchanged control body with `const W=WIDTH, H=HEIGHT, samples=3;` and its bundled
filter IDs, plus native-size `base.png` and `overlay.png` generated by the 30 Hz
runner. These explicit single-cell commands are useful when inspecting a failure.

```bash
# CELL is one new directory containing show.js, base.png and overlay.png.
# W/H are its declared native dimensions, not a scaling workaround.
cd "$CELL"
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
  "$INSTALL/bin/freej" edit render --show "$CELL/show.js" \
  --size "$W" "$H" --fps 60 --duration 1/20 -o "$CELL/60.mkv" --json
SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy \
  "$INSTALL/bin/freej" edit render --show "$CELL/show.js" \
  --size "$W" "$H" --fps 120 --duration 1/40 -o "$CELL/120.mkv" --json
ffprobe -v error -select_streams v:0 -count_frames -show_frames \
  -show_entries stream=codec_name,pix_fmt,width,height,avg_frame_rate,time_base,nb_read_frames:frame=pts,width,height:format=duration \
  -of json "$CELL/120.mkv" > "$CELL/120-probe.json"
ffmpeg -v error -i "$CELL/120.mkv" -pix_fmt rgba -f rawvideo "$CELL/120.rgba"
```

Decode all three rates to RGBA and compare the same three scene indices, each
exactly `W*H*4` bytes. Require three FFV1 frames, native dimensions, rational
cadence, strictly increasing PTS rounded to the nearest container tick and the
exclusive endpoint. Keep provider/script/media/binary hashes, commands and cwd
per cell. Full source-pixel checks and discriminating controls are in the 30 Hz
runner; 60/120 equality extends only its indexed output contract. Its injected
diagnostic clock measures no host durations. Do not collect real-time stats on
this correctness host.

## Full-show fixture and paired exports

Use a locally authorized copy of the input archive. Verify its SHA-256
`c011ed04c42cbc4d089b96243e4579efc3f280be3de3344678153318f107ff4d` and brief
SHA-256 `21f1b01af0938e93273a4b48deabdaa8cc1be0caf683520ea746edd2afa0c221`.
Extract `splash.js` unchanged. A deterministic synthetic fixture uses a 128×40
grid expanded to 1920×1200 in 15×30 cells. For each integer grid coordinate
`x,y`, start with RGB `(22+x,45+2*y,117+y)`. If
`10<x<83 && 6<=y<32`, use `(110,210,210)` on row six; otherwise use
`(124,169,189)` when `y%3==0 && x<28+(7*y)%54`, or `(30,39,55)`.
If `87<=x<122 && 12<=y<34`, use `(245,171,69)` for `y<14`, otherwise
`(69,99,128)` when `y%2!=0 && x<97+y%24`, or `(221,225,230)`.
Write top-to-bottom `reference.rgb`, a lossless `desktop.png`, and 5,120 luma
values rounded as `floor(.2126*r+.7152*g+.0722*b+.5)`. This is a synthetic
desktop, not the absent capture or Windows image-scaler oracle.

For 30/60, prefix the untouched suffix with `const fps=30, live=0, showFps=0;`
(or 60), then `const luma=[...];`. Record the suffix and complete input hashes.
The literal Linux case must report `filter not found: builtin:sobel`. Its
separate adapter prefixes these two wrappers:

```javascript
const HostFilter = globalThis.Filter;
globalThis.Filter = function(id) {
  return new HostFilter(id === "builtin:sobel" ? "sobel" : id);
};
const addNative = globalThis.add_layer;
globalThis.add_layer = function(layer) {
  const result = addNative(layer);
  if (layer instanceof VectorLayer) layer.set_blit("SRCALPHA");
  return result;
};
```

The following complete generic fixture command implements those formulas and
preserves the original byte suffix. It uses only Python's standard library and
the checked-in PNG helper. Encoded PNG bytes may differ from an older encoder;
the decoded RGB reference hash is the invariant. The generator and media remain
in the private result directory.

```bash
ARCHIVE=/absolute/path/to/authorized/PlanB-FreeJ.zip
FIXTURE="$RESULT/fixture"
export ARCHIVE FIXTURE CHECKOUT
python3 - <<'PY'
import hashlib, importlib.util, json, math, os, zipfile
from pathlib import Path
archive, out, repo = [Path(os.environ[k]) for k in ('ARCHIVE','FIXTURE','CHECKOUT')]
assert hashlib.sha256(archive.read_bytes()).hexdigest() == \
    'c011ed04c42cbc4d089b96243e4579efc3f280be3de3344678153318f107ff4d'
out.mkdir()
with zipfile.ZipFile(archive) as source:
    suffix = source.read('splash.js')
spec = importlib.util.spec_from_file_location('fixture_frames',repo/'tests/reference-frames.py')
frames = importlib.util.module_from_spec(spec); spec.loader.exec_module(frames)
rgb, luma = bytearray(1920*1200*3), []
for y in range(40):
    for x in range(128):
        color = (22+x,45+2*y,117+y)
        if 10<x<83 and 6<=y<32:
            color = (110,210,210) if y==6 else \
                ((124,169,189) if y%3==0 and x<28+(7*y)%54 else (30,39,55))
        if 87<=x<122 and 12<=y<34:
            color = (245,171,69) if y<14 else \
                ((69,99,128) if y%2 and x<97+y%24 else (221,225,230))
        r,g,b = color
        luma.append(math.floor(.2126*r+.7152*g+.0722*b+.5))
        for dy in range(30):
            start = 3*((30*y+dy)*1920+15*x)
            rgb[start:start+45] = bytes(color)*15
assert hashlib.sha256(rgb).hexdigest() == \
    '0cd7285b4139480022589b5dafe6d41865d50e01c50420782b5a4667798e6954'
(out/'reference.rgb').write_bytes(rgb)
frames.png(out/'desktop.png',1920,1200,rgb,channels=3)
id_adapter = ('const HostFilter = globalThis.Filter; globalThis.Filter = function(id){ '
              'return new HostFilter(id==="builtin:sobel" ? "sobel" : id); };\n').encode()
alpha_adapter = ('const addNative = globalThis.add_layer; globalThis.add_layer = function(l) '
                 '{ const result=addNative(l); if(l instanceof VectorLayer) '
                 'l.set_blit("SRCALPHA"); return result; };\n').encode()
for fps in (30,60):
    literal = (f'const fps={fps}, live=0, showFps=0;\nconst luma=['+
               ','.join(map(str,luma))+'];\n').encode()+suffix
    for name,prefix in [('show',b''),('linux',id_adapter),
                        ('alpha',alpha_adapter+id_adapter)]:
        data = prefix+literal
        assert data.endswith(suffix)
        (out/f'{name}{fps}.js').write_bytes(data)
manifest = {p.name:hashlib.sha256(p.read_bytes()).hexdigest() for p in out.iterdir()}
(out/'inputs.json').write_text(json.dumps(manifest,indent=2)+'\n')
PY
```

The result is `alpha30.js` / `alpha60.js`, with the original suffix intact.
An ID-only wrapper remains a separate black-frame control on this Linux host;
it must never be presented as the full-show reference. Run from the private
fixture directory, using the freshly installed binary:

```bash
cd "$FIXTURE"
export SDL_VIDEODRIVER=dummy SDL_AUDIODRIVER=dummy
# Literal Linux registration must fail; keep its actual exit and diagnostic.
for fps in 30 60; do
  set +e
  "$INSTALL/bin/freej" edit preview --show "show${fps}.js" --size 1920 1200 --fps "$fps" \
    --frames 0 -o "literal${fps}.png" > "literal${fps}.stdout" 2> "literal${fps}.stderr"
  literal_status=$?
  set -e
  test "$literal_status" -eq 2
  grep -Fq 'filter not found: builtin:sobel' "literal${fps}.stdout" "literal${fps}.stderr"
done
# ID-only is a distinct one-frame black control, not a full-quality baseline.
"$INSTALL/bin/freej" edit render --show linux30.js --size 1920 1200 --fps 30 \
  --duration 1/30 -o id-only.mkv
"$FFMPEG" -v error -i id-only.mkv -pix_fmt rgba -f rawvideo id-only.rgba
python3 - <<'PY'
from pathlib import Path
assert Path('id-only.rgba').read_bytes() == bytes((0,0,0,255))*(1920*1200)
PY
"$INSTALL/bin/freej" edit preview --show alpha30.js --size 1920 1200 --fps 30 \
  --frames 0,15,36,72,105,135,165,198,225,255,285,299 -o sheet30.png
"$INSTALL/bin/freej" edit render --show alpha30.js --size 1920 1200 --fps 30 \
  --duration 10 -o alpha30.mkv
"$INSTALL/bin/freej" edit preview --show alpha60.js --size 1920 1200 --fps 60 \
  --frames 0,30,72,144,210,270,330,396,450,510,570,599 -o sheet60.png
"$INSTALL/bin/freej" edit render --show alpha60.js --size 1920 1200 --fps 60 \
  --duration 10 -o alpha60.mkv
python3 -B "$CHECKOUT/tests/reference-frames.py" movies \
  --first alpha30.mkv --second alpha60.mkv --opening-rgb reference.rgb \
  --output frame-comparison
```

The baseline is an **independently retained** reference root with this layout:
`identity.json`, `frame-comparison/report.json`, and
`inputs/{alpha30.mkv,alpha60.mkv,alpha30.png,alpha60.png,alpha30.js,alpha60.js,reference.rgb}`.
These are the actual recovered names; the `.png` files are cue sheets. Obtain
the retained root and its original producer/source binding before starting the
candidate run. Do not initialize it from candidate output. If it is unavailable,
the historical parity claim is unavailable; cross-cadence agreement alone could
preserve the same regression twice.

This procedure pins the recovered report, source identity and all comparison
inputs. Its identity records precommit L4 HEAD
`de18332cf24b40176b3a22f34c2eab27ffe73b0d` and dirty digest
`23535b465a23011de5429b836f1029c4e1dc54076a570aee76e8b79a1d70d950`,
with the tested-byte bridge to accepted L4 recorded separately. It checks every
decoded baseline **and candidate** frame against all 300/600 recorded indices,
rejecting missing, shortened, extra or changed inputs. Both cue sheets are
compared with their correct retained filenames. All private bytes stay external.

```bash
BASELINE=/absolute/path/to/independently-retained-reference
export BASELINE FIXTURE CHECKOUT RESULT FFMPEG FFPROBE
python3 - <<'PY'
import hashlib, importlib.util, json, os
from contextlib import ExitStack
from pathlib import Path
baseline, fixture, repo, result = [Path(os.environ[k]) for k in
                                 ('BASELINE','FIXTURE','CHECKOUT','RESULT')]
out = result/'baseline-comparison'; out.mkdir()
spec = importlib.util.spec_from_file_location('paired_frames',repo/'tests/reference-frames.py')
frames = importlib.util.module_from_spec(spec); spec.loader.exec_module(frames)
expected = {
 'identity.json':'025b3e9afa2d91ab5819c7dd1156169fbbaacba4b126408c373585947071ea6e',
 'frame-comparison/report.json':'f1d646a015067bd821afbedde595559c2aba47020317bd64a1a7add2ded9fbdc',
 'inputs/alpha30.mkv':'2ffb7e341f33a59df843d94b0b13f9b34ba882eb84982bbad556a8643e674de5',
 'inputs/alpha60.mkv':'915bde82450d167ba697d63d3c964571a0061f8a7e4ff96901319c7cf5c3edd7',
 'inputs/alpha30.png':'817695b14a89d9a85548a618266ab630f5a15bc572b1d10e21fcb09faddffbac',
 'inputs/alpha60.png':'f620d4817157a56e92b43e47a2c2f71167f6bd3b3fb18fc042a6a1f321d616f7',
 'inputs/alpha30.js':'cf73c99a278cdba4557b4aa735face6c5df0d3e5d99d421d3a3c208a2588c779',
 'inputs/alpha60.js':'7b6a08539cbf3b16baa2f214a056cf58aaeaf336592838b84291fe934da80eb1',
 'inputs/reference.rgb':'0cd7285b4139480022589b5dafe6d41865d50e01c50420782b5a4667798e6954'}
report = {'status':'running','frames':{},'files':expected,'failures':[]}
try:
    for relative,digest in expected.items():
        path = baseline/relative
        assert path.is_file(), 'missing baseline: '+relative
        assert frames.file_hash(path) == digest, 'changed baseline: '+relative
    oracle = json.loads((baseline/'frame-comparison/report.json').read_text())
    assert oracle['status'] == 'passed'
    for fps,key in [(30,'frames_low'),(60,'frames_high')]:
        inventory = oracle[key]
        assert len(inventory) == fps*10
        assert [row['index'] for row in inventory] == list(range(fps*10))
        assert frames.file_hash(fixture/f'alpha{fps}.js') == expected[f'inputs/alpha{fps}.js']
        actual = fixture/f'alpha{fps}.mkv'; reference = baseline/f'inputs/alpha{fps}.mkv'
        for label,path in [('baseline',reference),('candidate',actual)]:
            frames.validate_probe(frames.probe(path,os.environ['FFPROBE'],out/f'{label}{fps}-probe.json'),
                                  1920,1200,fps,10)
        records = []; report['frames'][str(fps)] = records
        with ExitStack() as stack:
            old = stack.enter_context(frames.decoded(reference,os.environ['FFMPEG'],out/f'baseline{fps}-decode.log'))
            new = stack.enter_context(frames.decoded(actual,os.environ['FFMPEG'],out/f'candidate{fps}-decode.log'))
            for index in range(fps*10):
                before = frames.read_frame(old,1920*1200*4)
                after = frames.read_frame(new,1920*1200*4)
                old_hash, new_hash = frames.sha256(before), frames.sha256(after)
                row = {'index':index,'baseline':old_hash,'candidate':new_hash,
                       'exact':old_hash == new_hash == inventory[index]['sha256']}
                records.append(row)
                if not row['exact']:
                    difference = frames.metrics(before,after,1920)
                    report['failures'].append({'fps':fps,'index':index,'metrics':difference})
                    frames.png(out/f'difference-{fps}-{index}.png',1920,1200,
                               frames.difference_rgb(before,after),channels=3)
        frames.compare_images(baseline/f'inputs/alpha{fps}.png',fixture/f'sheet{fps}.png',
                              out/f'paired{fps}',os.environ['FFMPEG'])
    assert not report['failures'], 'decoded baseline parity failed'
    report['status'] = 'passed'
except Exception as error:
    report.update(status='failed',error=type(error).__name__+': '+str(error))
    raise
finally:
    (out/'report.json').write_text(json.dumps(report,indent=2)+'\n')
PY
```

The movie checker additionally retains PTS, opening comparison, exact terminal
rows, common-time paired sheet and absolute difference. Compare full native
rasters before thumbnailing. Retain every original command result without
cropping. The pinned digest is a guard, not permission to refresh a baseline or
replace a failed comparison with a new golden.

## Raw evidence index and retention

The review bundle is local validation evidence, not an installed runtime asset.
Logical locators below identify files relative to its retained evidence root;
they do not imply a public download. Keep a manifest of path, SHA-256, byte
length, original observation time, command/cwd, exit, candidate and coverage.
Archive that bundle separately when sharing this report. Source-only design
pages, including this report, are not installed. The tested Linux stage has
`share/doc/freej/gpu-benchmarks.md` and both guides under
`share/doc/freej/skills/freej/guide/`; it has no `share/doc/freej/windows.md`.
Windows ZIP/Setup staging instead copies the Windows reference to
`share/doc/freej/windows.md` and bundles both guides in that same skill-guide
directory. Setup also copies the packaged skill into the user's agent-skill
directory. These Windows locations are packaging contracts checked in source
and portable policy fixtures, not a new native Windows installation result.

| Logical evidence | What it establishes / limitation |
|---|---|
| `L10/artifacts.json`, `report.json` | Complete digest/length evidence index and candidate-bound command/results summary; the manifest excludes itself |
| `L10/correction-1/report.json`, `artifacts.json`, `ledger.json` | Corrected candidate and recipes: clean configure/tool binding, current 67-case CTest command, pinned 900-frame/cue comparison and six rejection controls; earlier evidence and observation times remain unchanged |
| `L10/hardware-handoff/report.json`, `protocol-report.json`, `artifacts.json`, `installed-docs.json` | Future native runbook and 102 synthetic protocol controls: 13 admitted fixtures, 89 rejected; no physical evidence or eligibility. Fresh Linux guide layout checked; PowerShell preflight remains unexecuted. Original focused results and observation times are retained. |
| `L10/installed-identity.json`, `commands.json`, `basics.json` | Fresh stage and build binary match; SDK/cache/media tools, help, script output and 25 GPU-policy CLI cases; off/auto CPU and unsupported explicit Vulkan |
| `L10/matrix30/latest.json`, resolved `report.json` | 54 exact independent controls, six explicit unsupported cells; per-cell source/trace/output identities and original results |
| `L10/target-matrix.json` | 108 exact three-index comparisons at 60/120, twelve unsupported high-resolution filter cells; native sizes and clocks |
| `L10/paired-controls.json`, `paired-evidence-binding.json` | 54 historical/current control pairs with identical input/provider metadata and exact pixels; portable Windows binary and unchanged production-source binding |
| `L10/reference-summary.json`, `reference/frame-comparison/report.json` | Fresh installed 900-frame reproduction, baseline hashes, 300 common times, margins and one-channel negative control |
| `L10/reference/paired-30`, `paired-60` | Paired cue sheets, zero absolute differences, metrics and decode results |
| `L10/negative-summary.json`, `negative-channel` | Separate comparator process rejects a one-code-step channel corruption at (0,0), exit 1; complete metrics and difference image retained |
| `L10/doc-reproduction`, `installed-docs.json` | Documented Python recipes executed; generated JS/RGB match recovered inputs byte for byte; 108 target pairs exact; installed guide copies remain source-identical |
| `L10/focused.xml`, `focused-extra.xml`, matching complete CTest logs | Individual executed-case identities and uncropped output; full-suite L1 gate remains separate |
| `L4/reference-recovered/identity.json`, `frame-comparison/report.json` | Recovered 900-frame reference; original precommit HEAD was `de18332cf24b40176b3a22f34c2eab27ffe73b0d`; accepted L4 `465fca24780bd0fdb138bd0fad478387756bb263` has a recorded tested-byte bridge |
| `L4/attribution-recovered/analysis/attribution-2gu4it0y/report.json` | Original observed stage counts and source-bound synthetic models; not current stage duration |
| `L5/reference-review`, `L5/full-review` | Historical still-cache pixel and operation/invalidation evidence; original observation times retained |
| `L6/ownership-repair/paired-report.json` | Historical portable Windows 24 eager/current cue pairs and 300/600 copy counts; records precommit L6 HEAD `166987903b622fd7b9d45eaf3b17869d42480e79`, not the later accepted commit identity |
| `L7` through `L9` sealed reports | Composition, vectors, effect and decoder design/reference checks; no device implementation or qualification |
| `hardware-svCKN3`, `hardware-retry-SXWm8o` | Separately authorized Windows direct Vulkan diagnostics on Intel Iris Xe, driver 101.7088, Vulkan 1.4.323, build 26100: 35/35 RGBA pixels exact, channel-swap rejection and layer-manifest warning; no SDL, display or timing result |

The recovered reference report SHA-256 is
`f1d646a015067bd821afbedde595559c2aba47020317bd64a1a7add2ded9fbdc`.
The evidence manifest is authoritative for the exact recovered bytes and their
current locations. Original scratch locations expired; lost historical raw
reports remain unavailable and are not represented as recovered. Recovery
paths and new retrieval times do not change original test times or precommit
source identities. Never substitute HEAD alone for a dirty candidate digest.
The recovered L4 executable identity records dirty-source digest
`23535b465a23011de5429b836f1029c4e1dc54076a570aee76e8b79a1d70d950`
alongside its precommit HEAD. The L6 paired report's candidate SHA is likewise
a precommit identity; the accepted commit and current binary binding are
separate evidence fields, not interchangeable labels.

The two small physical shader diagnostics share readback SHA-256
`045fe905b5054120f3f57ca78cb77d9e4d80fd9cd90a1033aeef00014d2c32c8`.
Their physical device provenance supports only those offscreen pixels. See the
[shader gate](plan-b-shader-check.md) for the separate local software procedure.
Native playback, installed Windows delivery, draw/transfer counts, memory
stability, physical refresh, completion deadlines and matched benefit remain
unavailable. The [existing hardware benchmark policy](gpu-benchmarks.md) governs
any later separately authorized run; this correctness report changes no
automatic eligibility.
