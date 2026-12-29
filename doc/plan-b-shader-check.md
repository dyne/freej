# Plan B shader correctness gate

The current local check verifies two existing shaders through direct Vulkan on
a software CPU device. All 35 RGBA pixels match an independent 7 × 5 oracle.
A separate process rejects a readback with exchanged red and blue channels.
This establishes offscreen shader output for that diagnostic. SDL GPU, FreeJ
composition, native Windows playback and physical display behavior remain
separate gates.

Read this alongside the [composition ownership design](plan-b-composition.md).
Both documents describe future integration. No production backend, shader,
runtime selector, build profile or qualification record changes here.

## Checked artifacts and pixels

The source inventory has twelve SPIR-V files under `src/gpu/shaders`, locked by
[`manifest.json`](../src/gpu/shaders/manifest.json), and one NV12 SPIR-V file
with its [separate lock](../src/gpu/nv12-shader.json). All thirteen artifact
digests match their locks. The existing verifiers also check source digests,
entry-point stages and metadata. The NV12 verifier checks its embedded header
bytes. These are source-artifact checks. They do not prove that an installed
executable contains or executes those bytes.

The standalone draw loads only these two artifacts.

| Artifact | SHA-256 |
|---|---|
| `quad.vert.spv` | `f5ff945d5cc12942fd1982b3054e1ba1695b54f3821c478eb002f8d0b3479b9f` |
| `solid.frag.spv` | `a990cc3e59095da6a6d2d1f24602e1f10ce3d36bb4dec9b999443716821cfc44` |

For `0 <= x < 7` and `0 <= y < 5`, the independent expected RGBA bytes are
`(17 + 23*x + 3*y, 31 + 7*x + 29*y, 211 - 19*x - 11*y,
255 - 13*x - 17*y)`. Rows run from top to bottom and pixels from left to right.
The output contains exactly 140 bytes. Its SHA-256 is
`045fe905b5054120f3f57ca78cb77d9e4d80fd9cd90a1033aeef00014d2c32c8`.
Compare bytes before relying on the hash. Retain the expected and actual bytes,
each pixel's result and all differing coordinates/channels for a failed run.

The diagnostic builds one 7 × 5 RGBA8 color target. It records 35 scissored quad
draws with independently specified color uniforms, copies that target into a
host-visible buffer and waits for its verification work to finish. It does not
load a still texture, sample a dynamic texture, blend a layer stack, preserve
history, acquire a swapchain or invoke FreeJ's SDL device owner.

## Reproduce with the existing correctness kit

Use the separately supplied correctness kit containing `check-shaders.sh`,
`verify-spv.cpp` and `oracle.py`. It is an external diagnostic input, outside the
installed FreeJ package. Keep its file digests with the result. Required local
tools are Bash, Python 3, `g++` with C++20 support, existing Vulkan headers/loader and an
already available software Vulkan ICD. No shader compiler is needed. A missing
prerequisite leaves this check unavailable until supplied through a separately
authorized setup.

Run the following blocks in one Bash shell. Use absolute paths and a fresh
result area outside the checkout. The first block fails if that area already
exists. All example outputs stay there. Verify the current source artifacts
before drawing.

```sh
set -euo pipefail
CORRECTNESS_KIT=/absolute/path/to/existing/correctness-kit
CHECKOUT=/absolute/path/to/freej
RESULT_ROOT=/absolute/path/to/new/correctness-result
RESULT="$RESULT_ROOT/software"
mkdir "$RESULT_ROOT"
command -v g++
g++ --version > "$RESULT_ROOT/compiler-version.log"
python3 -B "$CHECKOUT/tools/gpu/shaders.py" \
  > "$RESULT_ROOT/shader-manifest.checked.json"
python3 -B "$CHECKOUT/tools/gpu/nv12_shader.py" \
  > "$RESULT_ROOT/nv12.checked.log"
python3 -B "$CHECKOUT/tools/gpu/portable_shaders.py" \
  > "$RESULT_ROOT/portable-manifest.checked.log"
```

Select the existing software manifest for this host. The kit creates the new
`software` subdirectory. It scopes `VK_DRIVER_FILES` to
its child process tree and clears conflicting test/ICD overrides there. Keep
that selection out of FreeJ defaults, packaging and global environment files.
The `cpu` argument requires a CPU adapter. It cannot silently become a physical
adapter result.

```sh
# Later authorized hardware child: clear VK_DRIVER_FILES, VK_ICD_FILENAMES and FREEJ_GPU_TEST_ICD.
# Require a physical adapter and actual draw with a GPU-capable dynamic build.
# Check the SDL/FreeJ integration separately from this direct Vulkan diagnostic.
SOFTWARE_ICD=/absolute/path/to/existing/software-icd.json \
  bash "$CORRECTNESS_KIT/check-shaders.sh" cpu "$CHECKOUT" "$RESULT" \
  > "$RESULT_ROOT/software.log" 2>&1
```

The kit combines compilation and linking in one `g++` call. Record the observed
compiler identity. A ccache wrapper can pass this call through as
`called_for_link`, so its presence does not establish compile caching. A split
build should cache compilation only and invoke the compiler directly for
linking. Do not select a target SDK compiler that cannot link this host's Vulkan
loader. This diagnostic executable is a distinct host build from the static
musl FreeJ executable.

Retain `verify-spv`, `device.log`, `comparison.log` and `cpu.rgba`, plus compiler,
loader, ICD, diagnostic-source and shader identities. Confirm that the shader
links in the new result directory resolve to the intended checkout. Record the
adapter class actually printed. Success requires exact oracle bytes and a
successful command exit. Initialization alone is insufficient.

Run the following independent corrupted-channel control after a successful
draw. It modifies only a copy of the validation bytes. The unmodified kit oracle
must reject that copy in a separate process.

```sh
python3 - "$RESULT/cpu.rgba" "$RESULT/channel-swap.rgba" <<'PY'
from pathlib import Path
import sys
pixels = bytearray(Path(sys.argv[1]).read_bytes())
assert len(pixels) == 140
for i in range(0, len(pixels), 4):
    pixels[i], pixels[i + 2] = pixels[i + 2], pixels[i]
Path(sys.argv[2]).write_bytes(pixels)
PY
if python3 "$CORRECTNESS_KIT/oracle.py" "$CHECKOUT/src/gpu/shaders" \
    "$RESULT/channel-swap.rgba" > "$RESULT/channel-swap.log" 2>&1
then
  echo 'Corrupted-channel control was incorrectly accepted' >&2
  exit 1
else
  status=$?
  test "$status" -eq 1 || exit 1
fi
grep -Fq 'assert len(actual)==140 and actual==expected' \
  "$RESULT/channel-swap.log" || exit 1
tail -n 1 "$RESULT/channel-swap.log" | grep -Fxq 'AssertionError' || exit 1
```

The traceback must identify the supplied oracle's exact pixel assertion and
end in its bare `AssertionError`. Its earlier manifest assertions cannot satisfy
this check. Verify the oracle source/digest before using that assertion text.
A missing file, unavailable interpreter or changed shader lock is a setup
failure. It cannot satisfy the corrupted-channel gate.
This channel exchange changes RGB while preserving every alpha byte and the
140-byte length. Keep both files and compare their differing coordinates.

## Capability matrix

| Lane | Current evidence | Limit and next gate |
|---|---|---|
| Source SPIR-V inventory | Thirteen artifact hashes, source locks, entry points and metadata verified without regeneration | Hash integrity provides no driver or installed-runtime proof. |
| Direct Vulkan on the local software CPU device | Two shaders, 35/35 exact RGBA pixels, explicit readback and corrupted-channel rejection | No sampled layer texture, SDL, swapchain, composition or performance result. |
| Separate physical-device diagnostics | Two prior, separately authorized direct Vulkan offscreen checks, on 2026-12-28 and 2026-12-29, matched 35/35 RGBA pixels and the same 140 readback bytes | Both recorded a Vulkan registry layer-manifest lookup warning. Neither check exercised SDL GPU or FreeJ playback. No Windows runtime availability or qualification follows. |
| SDL offscreen probe | Current [`device_probe.cpp`](../src/gpu/device_probe.cpp) uses SDL GPU APIs for its own target, shaders, command and fence | Not executed by the direct Vulkan kit. A GPU-capable dynamic build and matching device need a separate run. |
| Integrated live composition | Current native sources have uploads, history, placement and presentation primitives | The proposed stricter recovery/resize lane is unimplemented. Plan B SDL draws and transfer behavior remain unverified. |
| Static musl FreeJ | CPU-only build and real CLI policy checks | An ICD cannot enable a compiled-out backend. CPU exports remain exact and independent. |
| Windows-lite | Portable parser, policy and package checks plus current build-source inspection | Current host links the CPU surface presenter. Native installed Windows composition and presentation remain unverified. |
| Strict static and WASM | Existing build-policy exclusions retained | No device path is introduced by this design or the shader files. |
| DXIL and MSL variants | Existing portable manifest and interface checks retained | Offline DXIL and MSL source do not enable Direct3D12 or Metal runtime selection. Native draws remain separate. |
| Automatic eligibility | Shipped qualification table is empty | No software, standalone diagnostic or retained offscreen result adds an eligible class. |

The software check is a validation readback lane. Its 140-byte download is
intentional and disclosed. Future display-only composition must report **zero
display downloads**. Keep display counters separate from explicit pixel
validation reads, CPU observations and completion drains. Never subtract
validation transfers from a combined total to present it as a download-free
display run. Use separate executions or distinct, attributable records.

## Windows and platform policy boundary

[`GpuBackend.cmake`](../cmake/GpuBackend.cmake) checks compile/link capability
and embedded inputs. It does not execute a driver. Strict static, WASM and
Windows-lite retain their CPU exclusions. Requiring `FREEJ_GPU=ON` in an
excluded profile fails configuration. Changing an ICD or adding shader files
cannot bypass that gate.

The Windows-lite branch in [`src/CMakeLists.txt`](../src/CMakeLists.txt) returns
before the native GPU runtime is linked. Its separate
[`GpuOptions`](../src/windows/gpu_options.h) parser preserves these outcomes.

| Windows-lite request | Current result |
|---|---|
| Ordinary startup without GPU options | CPU path with no new GPU diagnostic. |
| `--gpu=off` | CPU path, `reason=off`. |
| `--gpu=auto` | CPU path, `reason=windows-profile-cpu-only`. |
| `--gpu-info` | Reports `compiled=none`, `requested=auto`, `used=cpu` and stops before playback. |
| Forced `vulkan`, `direct3d12` or `metal` | Exit 2 with `compiled-out`, without starting the requested show. |
| Invalid, incomplete or duplicate selectors | Exit 2 under the existing parser contract. |

The full native parser has its own policy. A static musl diagnostic reports
`compiled=none`, auto stays CPU and forced Vulkan fails with exit 2.
Direct3D12/Metal selectors fail as unavailable native drivers even though
offline assets exist. On an eligible dynamic build, device creation and a
verified probe draw still do not establish qualified live composition.
Keep these policies and their native CLI/portable tests unchanged.

A future Windows integration needs an explicitly reviewed adapter between its
`ShowHost` and the single native device owner. It must preserve its CPU mixer,
atomic drawing publication, existing pacing/audio clocks, cancellation and
export path. Define claim/release and same-device sampled-target support before
any window switches presenters. Verify its Windows compiler/SDL linkage,
installed executable identity, dependency closure and packaging tests. Existing
source compilation or a direct Vulkan program cannot supply that delivery proof.

## Future still and dynamic-texture preflight

Perform coarse build/profile and device checks before selecting a GPU lane.
Then run the normal JS, producer and effect work once, freeze its post-effect
inputs and perform whole-frame admission before recording commands.

1. Match the actual device, epoch, shader format and source-artifact inventory.
   Require RGBA8 support for the combined sampled color-target usage used by
   composition. The simple solid-target probe alone does not test that usage.
2. Freeze still and dynamic CPU-backed inputs with explicit dimensions, encoding,
   stride, allocation capacity, source incarnation and content generation.
   Preserve hidden RGB and straight alpha. A still with changed placement or
   opacity can retain its content key. Dynamic content requires a new generation.
   Keep whole-generation damage until a later damage proof exists.
3. Keep CPU effects in order, including temporal effects at zero opacity.
   Retain their outputs through fallback. Apply only the existing audited still
   reuse contract. Never infer purity from a display name or parameter count.
4. Preflight every placement, scale, crop, blend and opacity operation against
   the exact CPU oracle. Unknown support selects CPU for the whole tick.
   Immutable CPU observations and exports select their CPU path before GPU work.
5. Apply the ownership design's device and CPU reservations with both old and
   pending extents, actual pitches, replay scratch, seed/history and metadata.
   Pin sources through all consumers. Reject feedback, stale epochs and pressure
   before submission. A partial failure uses frozen inputs without another
   producer, JS or plugin evaluation.
6. Require the sealed resize, fence-less submit and post-commit recovery rules.
   A whole-canvas CPU seed must itself remain retained and counted. A borrowed
   texture handle or a swapchain image is never a recovery basis.

These are proposed preconditions. No preflight implementation or new runtime
admission rule is delivered here.

## Future integration cases and physical-device gate

Run exact CPU/GPU pixel comparisons separately from display/completion runs.
Use asymmetric channels, transparent pixels with hidden RGB and known source
generations. Composition has no vector-boundary tolerance.

| Case | Required assertions before integration acceptance |
|---|---|
| Still reuse and dynamic generations | Initial still upload is counted. An unchanged resident generation uploads zero bytes. Replacement, encoding, pitch and epoch changes invalidate it. Hold an old dynamic generation in flight and prove bounded distinct storage and retirement. |
| Scale, placement and crop | Match CPU integer placement, dimensions, fit rules, sampling and clipping on asymmetric checker/impulse images. Preserve terminal margins. Out-of-bounds and unsupported cases select exact CPU fallback. |
| Opacity and ordering | Compare 0, 1, 127, 254 and 255 alpha/opacity, overlapping layers and multiple backgrounds. Match hidden RGB, channel order, encoded arithmetic and layer order exactly. |
| History and seeds | Exercise clear, no-clear, empty frames and retained CPU seeds. The initial lane keeps accumulation on CPU. Exact recovery preserves its prior revision and never blends an already committed result again. |
| Mixed CPU effects | Count each temporal/stateful effect once per applicable tick, including zero opacity. Fail after filtering and prove fallback uses the owned result. An unsupported effect never becomes a similarly named shader. |
| Partial failure and device loss | Inject preparation, upload, allocation, encode, fence-less submit, post-submit present and epoch-loss failures. Check one logical commit, no repeated callback/effect, correct retirement and an explicit error if exact recovery is unavailable. |
| Resize and stale drawable | Include a larger old history followed by a smaller target with padded pitches. Resolve the old evaluated tick before new-extent clear. Hold in-flight fences and null/minimized/out-of-date drawable states. Check old leases and fresh presentation values. |
| CPU consumers and fallback | Known exports stay CPU. Late observations recover the exact committed clear/seed revision from retained inputs. Repeated reads reuse that CPU result. Validation downloads have their own lane and counters. |
| Two outputs | Before expanding the one-output lane, prove one shared device, distinct history/window identities, independent blocked-output behavior and shared-source pins. Apply the same 64 MiB pool jointly. Detach and resize one output without corrupting the other. |
| Pressure and teardown | Hold completion, fill both slots, exhaust source/byte reservations and detach before/after submit. Keep the queue bounded, retain exact history and release every claim before destroying its window. Include the transient replacement fence. |

On a future separately authorized physical host, clear `VK_DRIVER_FILES`,
`VK_ICD_FILENAMES` and `FREEJ_GPU_TEST_ICD` in the diagnostic child. Require a
GPU-capable dynamic FreeJ build, actual non-software adapter identity and a
successful SDL draw with matched artifacts before interpreting an integrated
run. A different ICD cannot enable Windows-lite or a compiled-out static build.

Then follow [the existing hardware qualification procedure](gpu-benchmarks.md)
with the actual display, installed revision, driver, refresh and power state.
Retain exact matched inputs, pixel/recovery checks, resource/transfer counters
and separate display/completion records. Keep its warmup, sample, repetition,
memory, deadline and benefit gates unchanged. The full-quality show and its
physical display cadence need their own evidence. The automatic qualification
table stays empty until that separate procedure has passed review.
