# Plan B effect equivalence and CPU barriers

This document specifies a future experiment. It adds no GPU effect, decoder,
dependency, plugin ABI, runtime selector or qualification entry. The current
static build executes CPU references; a test named `gpu-color` can pass without
a GPU. Windows-lite remains CPU-only. Exact CPU and offline pixels remain the
contract. The vector boundary tolerance in the [vector gate](plan-b-vector-gate.md)
does not apply to effect pixels, filter borders, transforms or alpha semantics.

The audit starts at FreeJ `95d05b5f80fc77b565b5c58ee2461483d0c15fbd`.
Read this alongside [composition ownership](plan-b-composition.md),
[still-effect provenance](frei0r-still-audit.md) and the
[shader diagnostic limits](plan-b-shader-check.md). The latter diagnostic only
checks the existing quad and solid stages; it establishes no effect equivalence.

## Identify the operation before comparing it

Names do not identify algorithms. Record the FreeJ revision, operation enum,
canonical provider registration, plugin instance, all parameters and their clock,
source incarnation/generation, dimensions, stride, frame format, timestamp and
alpha convention. For a future device run also record SDL build, shader manifest
and binary digests, backend, physical adapter/driver and device generation.
Record requested and used paths separately, including the fallback reason.

The local CPU reference environment uses FreeJ version 2.27.0, SDL headers
3.4.20 and Cairo headers 1.18.6 in a Release x86_64 musl build. These version
strings alone do not identify a binary or establish a runtime graphics provider. The linked frei0r
bundle advertises 3.8.0. Its audited archive digest is
`c4f562d09f9fce1877981eeb52820b02ec47d306615b79af8d9055ed8bce82f3`,
from frei0r source revision `72dabf9034afa956cd7403cc8aca3bb9fcab7e11`.
The canonical descriptor pointer and this exact archive are both required for
the existing still audit; a DLL, display-name alias, copied descriptor, alternate
compiler or Windows archive is excluded. Preserve the existing notices.

## Named operation matrix

The first four rows describe native private contracts, not mappings from frei0r
names. `ColorInput::plugin` and `SpatialInput::plugin` reject any nonempty value
as `unsupported-effect-plugin`. Their packed `rgba32` frame words use
`0xAARRGGBB`; test readbacks explicitly serialize R,G,B,A bytes. Do not infer the
byte order from that word notation or from a PNG decoder.

| Operation | Exact CPU oracle and arithmetic | Support decision and fallback |
|---|---|---|
| Native brightness | [`color_scalar`](../src/gpu/color.cpp): quantize amount in [-1,1] with `floor(amount*255+0.5)`, add to each encoded RGB byte, clamp to [0,255]; copy alpha and process hidden RGB. | Existing native contract only. Compare every byte against the independent calculation in `tests/gpu/color.py`. A frei0r brightness instance stays on its actual CPU implementation. |
| Native contrast | Same scalar: amount in [0,2] quantized to Q8; `128 + floor(((c-128)*amountQ8+128)/256)`, then clamp per stage. Negative half ties use mathematical floor. | Native contract only; no automatic equivalence to `contrast0r`. Invalid/nonfinite controls fall back before execution. |
| Native saturation and chroma key | Saturation uses integer luma `(77R+150G+29B+128)/256`, Q8 distance from luma, then clamp. Key uses maximum absolute RGB distance to the quantized key, byte threshold/softness, and `(alpha*coverage+127)/255`; RGB is preserved. | Encoded code values, no linear-light or gamma conversion. Key changes alpha and ends a fused color run. Arbitrary color plugins remain CPU. |
| Native Gaussian blur | [`spatial_scalar`](../src/gpu/spatial.cpp): radius 0..8, fixed normalized Q14 weights summing to 16384; horizontal then vertical; clamp sample coordinates; independently filter straight R,G,B,A including hidden RGB; round `(sum+8192)/16384` after **each** axis. Radius zero is identity. | Existing spatial contract only. No replacement of Cairo masks, glow or a frei0r blur by name. Invalid extents/radius/layout/source use CPU before submitting anything. |
| Sobel | Actual audited frei0r instance, independently checked in `tests/show-replay/still-effect-audit.cpp`: each RGB lane computes `min(255,abs(Gx)+abs(Gy))` with 3x3 [1,2,1] Sobel kernels; copy first/last rows and columns and all alpha. | Immutable still: keep the existing audited CPU cache. Changing source: CPU; a separate shader experiment remains unimplemented. Image analysis, luma gradients, Euclidean magnitude and zero/clamped borders are different operations. |
| Invert0r | Same audited provider: `255-c` for RGB, copied alpha including hidden RGB; plugin reports 0.9 and zero parameters. Sobel reports 0.2 and zero parameters. Both ignore time and keep dimensions per instance. | Existing bounded CPU reuse only for the exact audited still case. No native color enum implements an invert0r substitution. Any unaudited provider runs normally. |
| Blend and layer opacity | [`freej_mixer::Renderer`](../src/mixer.cpp), production `Blitter`, and `tests/mixer/reference.py`: perform the registered operator first; fade its completed result against the previous destination with `(after*opacity+before*(255-opacity)+127)/255`. SDL/SRCALPHA/ALPHA use their actual CPU callbacks. | [`plan_placement`](../src/gpu/placement.cpp) requires qualified SDL blend arithmetic or a canonical linear callback. Historical MEAN aliases ADD; MULT saturates the byte product. Do not replace these with conventional mean/multiply or multiply source alpha by layer opacity ahead of the operator. Unsupported/unqualified arithmetic uses CPU. |
| Transform, fit and crop | [`sdl_screen.cpp`](../src/sdl_screen.cpp) calls bundled `rotozoomSurface`/`zoomSurface`, including integer bounds and flip rules. The Windows/general mixer `place` uses `fit_layout_rects` and SDL linear scaling. Editor placement has a separate pixel-center oracle in `tests/gpu/layout.cpp`. | These are distinct host paths. Existing GPU placement rejects filtered transforms and bounds scale/rotation/fixed-point conversions. No linear/nearest/Lanczos substitution across hosts. Keep unsupported sampling and out-of-range transforms on CPU. |
| Glow, gradients and vector mask blur | Preserve actual Cairo command order, gradients, overlap and alpha in [`VectorPainter`](../src/vector_painter.cpp). `blur_mask` requires an A8 group, integer radius 0..128 and budget; it performs two horizontal+vertical box-filter pairs, with transparent samples outside the extent and byte rounding after each axis. | No generic glow opcode exists in `color.cpp` or `spatial.cpp`. Plan B's repeated translucent strokes/gradients are not a Gaussian blur. Keep the whole drawing on Cairo under the vector fallback contract until separately proven. Frei0r glow variants also remain their actual CPU instances. |

Color planning additionally requires nonzero immutable publication identity,
tightly packed `rgba32`, exact pixel count, extents at most 8192 and payload at
most 64 MiB. Spatial input is either a valid frame or its explicit procedural
source, never both. The generator's seed and nonnegative nanosecond clock are
inputs: phase is `(clock/1000000)%256`. Neither native planner audits a plugin.
The frei0r boundary separately requires multiples of eight in [8,2048] and
private aligned ABI buffers; native planner extents do not relax that limit.

## Still reuse and changing input

The [still cache](frei0r-still-audit.md) admits exactly one active audited
Sobel or invert0r on an immutable native ImageLayer, inside its 64 MiB result
LRU. Source exposure, generation/layout/format changes, instance reset or
replacement, error, detach and ineligible chain state invalidate reuse.
Placement/opacity happen after filtering. A cache hit still publishes owned
pixels and can still require composition and upload. Mutable drawing, video,
mixed chains, parameters, temporal/stateful filters and unverified providers
retain ordinary per-frame calls, including at zero layer opacity.

A future device effect on changing input must demonstrate a distinct need:
one fresh source generation per frame with measured upload counts and exact
pixels at matched timestamps. That is a correctness experiment here; counts
do not establish speed. A fixed desktop already computed once by the CPU cache
provides no evidence that a shader removes repeated filter work. Changing a
control or source without changing the resource/cache key is a failure, even
when dimensions and display name stay constant.

For example, the pinned frei0r Brightness 0.2 plugin has one control mapped to
`int((value-0.5)*512)` and applies a channel-dependent LUT toward black or
white. Its CPU source is `src/filter/brightness/brightness.c` in that bundle.
Native brightness adds one constant to every RGB channel. These are different
contracts even before considering their distinct control ranges. The existing
`edit-effects` test exercises actual catalog effects, automation clocks,
bypass and order; passing native color tests cannot replace that evidence.

## Ordered chains and failure ownership

[`plan_chain` and `evaluate_chain`](../src/gpu/fusion.cpp) validate **all** later
steps before a callback. Chains have 1..64 steps. Compatible native brightness,
contrast and saturation can share runs of at most eight operations. Preserve
quantization and clamping after every operation. Chroma key, plugin, temporal,
branch, spatial and alpha steps form boundaries; an observed output also ends
the run. Moving a barrier or observer changes semantics even with identical
final names. This is a private native interface, not an expanded frei0r ABI.

CPU callbacks run once in order and retain mutable closure/plugin identity.
Their result must have the same valid extent and timestamp. Each accepted run
is copied into an independently owned publication (`chain_frame`) so borrowed
or relabelled content cannot collide with a later GPU upload key. Retain every
observed intermediate until its consumer releases it. Invalid later controls
must prevent an earlier stateful callback from running. Empty output, exception
or submission failure stops the chain; the evaluator does not retry or replay
the callback. A future host must not turn that failure into whole-chain replay.

The existing [`chain_gpu`](../src/gpu/fusion_gpu.cpp) materializes native color
runs for its CPU evaluator. Its readbacks are not a proof of a resident
display chain. The future composition design instead preflights CPU consumers
and unsupported work before mutating state. Initially keep a mixed/temporal
chain on CPU as one ordered unit and upload its final owned output only when
changed. Never run a GPU prefix, download it, then discover an unplanned plugin.
Never feed, run JavaScript or execute a stateful filter again for fallback.
Failure after a stateful boundary must preserve the frame error/last committed
history according to the host contract, not re-execute that boundary.

For a future resident native-only path, keep source/intermediate/output textures
on the compositor's device, pin source leases and reserve all scratch/upload
bytes before work. Device epoch, incarnation, generation, layout and operation
parameters identify resources. Submission does not retire them: fences,
consumer release and history ownership do. Handle pre-submit failure by
discarding private work; retire submitted work only after completion. Use the
composition loss/resize/detach rules, with no second device or unbounded queue.

Count actual uploads and payload bytes, downloads by **purpose** (CPU consumer,
validation, display), copies/materializations, draws, submissions, allocations,
in-flight bytes, waits, fallbacks and plugin calls per source/frame. Display
downloads must be zero; validation reads are a separate lane. A CPU barrier's
download is still a real transfer and cannot be relabelled validation to pass
the gate. A packed 1920x1200 RGBA upload is 9,216,000 payload bytes; use actual
pitch and generation counts. Do not infer latency or throughput from bytes.

## Executable CPU checks and future gates

[`plan-b-effect-fixtures.json`](plan-b-effect-fixtures.json) gives case IDs,
oracles, discriminating controls, accounting and fallback expectations. These
are specifications, not new registered tests or hardware results. Existing
registered CTests supply the available CPU evidence. Start at the repository
root with `build` already configured for the matching static Release profile,
`BUILD_TESTING=ON`, the audited frei0r bundle and the locally prepared SDK, as
described in [native profiles](native-profiles.md), [native checks](native-ci.md)
and [INSTALL](../INSTALL). Put that SDK's tools, including its compiler,
`ffmpeg` and `ffprobe`, on `PATH`. The build and its private install/test
directories must be writable. Preserve the configured feature and dependency
inputs; this recipe does not configure or install dependencies.

Build the complete default target first. The selected tests also need
`freej-script-test` and the installable CLI, schemas and other install artifacts
used by `edit-effects`; building only the scalar drivers is insufficient.

```sh
cmake --build build --parallel 8
ctest --test-dir build --no-tests=error --output-on-failure \
  --output-junit effect-cpu.xml \
  -R '^(gpu-(color|spatial|fusion|layout|configure|shader-assets|platforms-formats|platforms-windows|platforms-windows-smoke)|frei0r-(still-audit|still-cache|host-test|mixers|controls)|mixer-reference|freej-script-vector-(atomic|path)|edit-effects)$' -j 2
```

This selects 18 registered cases in the matching profile. In this host-only
static profile those commands execute scalar and CPU paths.
They cannot validate SDL effect draws, shader pixels, transfer counters or
physical device behavior. The existing Python color/spatial/fusion tests retain
individual case descriptors, byte offsets and captures in new evidence
subdirectories, independent scalar oracles and aggregate negative-control
reports. Preserve individual mismatch evidence as well: case ID, RGBA channel,
maximum/count, first and worst coordinates, expected/actual bytes and hashes.
Keep raw captures and command/exit provenance outside Git. Existing still tests
print each executed case; skips and unsupported providers must remain visible.

Before a future effect implementation, register its fixture gates with CTest
and prove each negative control fails the exact comparison. Run asymmetric
RGB/alpha and hidden RGB fixtures; impulses in every border and corner; precision
half-ties/saturation; animated sources, parameters and clocks; noncommuting
chains; arbitrary temporal DLLs; invalid later steps; allocation, submission
and loss failures. Require exact effect pixels and all intermediate observers.
The actual native DLL/provider gate and physical device draws remain future
separately authorized work. Clear software ICD overrides and follow the
[hardware procedure](gpu-benchmarks.md); never change FreeJ defaults to select
a diagnostic driver. CPU-only or effects-disabled tests cannot satisfy it.

No operation is admitted by visual resemblance. A mismatch in color, border,
ordering, alpha or plugin state keeps the operation on CPU pending review.
