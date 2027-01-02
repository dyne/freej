# FreeJ optimization priorities

This is a work plan for the Windows live host and shared rendering code.
The baseline is the v2.31.0 development series through the unified Filter
branch (15c1376a). See [Windows measurements](windows-live-benchmark.md)
for the machine, fixture, pacing, setup and readback methodology.

## Reduce calls between JavaScript and native code

A 129-point polyline takes 130 calls to create with `path()`, `moveTo()` and
128 `lineTo()` calls. With `path(xy)` it takes one. For 40 such lines that
changes 5,200 calls into 40 before painting. Use `stroke(xy)` directly
when there is no need to measure or reuse the path. Use `Float64Array`
to preserve JavaScript coordinates and `Float32Array` when that precision
is sufficient. The [drawing example](windows.md#batch-polyline-points)
uses the same measured geometry as scalar submission.

The motivation is interpreter portability. A future experiment with
QuickJS-NG should compare executable and installed size, startup, peak
memory, path construction and complete show times on identical workloads.
The current measurements use SpiderMonkey. They say nothing about the
relative performance of a replacement interpreter. The native `GeoPath`
builder takes interleaved floats or doubles and owns its segments. A new
binding only needs to validate the input and borrow the view during the
call. Keep the existing JS API and CPU renderer as the reference.

### Windows batch measurements

Run `freej -j tests/windows/vector-batch.js` from the repository root.
After warmup, two trials building 12,000 measured paths of 129 points
took 94 and 152 ms with scalar calls and 75 and 77 ms with a reused
`Float64Array`. This includes the path wrapper and a length check.
It excludes generating coordinates, rasterization and presentation.
The spread between scalar trials makes a precise speedup estimate unreliable.

For the private full-quality 1920 x 1200 fixture, only the loop constructing
each of the 40 measured paths changed. The new loop filled a fresh
`Float64Array` for each active line and called `g.path(xy)`. Four Vulkan
deadline runs each submitted 75 frames per pose at 1.6, 3.3, 5.5 and 7.6
seconds. The following frame times exclude the first setup step.

| Run order | Setup ms | Median ms | p95 ms | Missed slots after setup |
|---|---:|---:|---:|---:|
| Scalar | 451 | 33.35 | 34.24 | 0 |
| Batch | 451 | 33.32 | 34.35 | 0 |
| Batch | 448 | 33.34 | 34.40 | 0 |
| Scalar | 892 | 33.34 | 34.32 | 0 |

All four runs uploaded 59,392,000 bytes each with zero fallbacks. Separate
CPU and Vulkan readbacks using both APIs matched byte for byte at those
four poses, 9.5 seconds and 299/30 seconds. The results show fewer calls
and faster isolated path construction. Paced playback showed no consistent
frame-time improvement and p95 remained above 33.33 ms.

## Optimize the work that remains

The original 108-step Windows sample attributed 14.15 ms to rasterization,
3.41 ms to conversion, 2.23 ms to host submission and 1.64 ms to exclusive
native callback work. The 7.13 ms intentional wait is pacing. Earlier
callback figures included Cairo work. Batching leaves the strokes, clipping,
gradients and JS coordinate calculations intact.

1. Profile repeated Cairo strokes of the same geometry with different
   styles, trim windows and clips. Measure the cost of constructing JS
   wrappers for newly trimmed paths. Existing path sampling uses binary
   search. Avoid changing its algorithm without a measured reason.
2. Check opaque surfaces for unnecessary alpha conversion. Keep premultiplied
   pixels through compatible steps and test translucent edges, text, gradients
   and transparent RGB before moving a conversion boundary.
3. Measure full-surface comparisons and uploads separately. Live Vulkan
   runs uploaded up to 2.95 GB in ten seconds. Use trusted generations for
   immutable images. Test partial updates for small overlays only when old
   and new bounds, clearing, stroke width and filter spread are known.
4. Split the 354 to 917 ms observed Vulkan setup time into device creation,
   pipeline creation, first allocation, upload and presentation. Investigate
   reuse in repeated SDK playback while preserving device-loss recovery.
5. For video mixing, measure decoding, NV12 conversion, transfers and
   encoding before investing in hardware decoder interop. Preserve software
   decoding and CPU output for readback, recording and unsupported devices.

## GPU effect candidates

The installed Windows editor and local build each reported 100 one-input
filters with `freej edit capabilities --json`. A DLL filename alone does not
establish availability or equivalence. Source review used a frei0r checkout
based on 3.9.0. The local Windows build used the 3.10.0 release. Verify
against the actual packaged binaries before enabling automatic selection.

| Order | Candidates | Implementation and checks |
|---|---|---|
| 1 | invert0r | Reuse the existing invert operation. Verify RGB inversion and unchanged alpha. |
| 2 | brightness, contrast0r, gamma, threshold0r, posterize | Generate byte lookup tables when controls change. Check all 256 input levels, rounding, saturation and endpoints. |
| 3 | bw0r, luminance, saturat0r, tint0r | Use integer color math. Preserve the difference between average gray and weighted luminance. |
| 4 | transparency, scanline0r, letterb0xed, flippo | Verify alpha clamping, alternating rows, borders and coordinate reversal. |
| 5 | rgbsplit0r, vignette, bluescreen0r, colordistance | Test channel offsets, distance metrics, key edges and color order. |
| 6 | emboss, sharpness, edgeglow, distort0r, kaleid0sc0pe, lenscorrection, whirlpinch0r, pixeliz0r | Check spatial sampling and border rules. Block averaging needs more than a nearest-neighbor sample. |

Delay historical or recursive effects such as delay0r, motiondiff0r,
denoise_hqdn3d, lightgraffiti, vertigo and slitscan0r until seeking,
bounded history and device recovery have explicit semantics. Histogram
and sorting effects also need a separate cost study.

### Share color processing

A three-channel 8-bit lookup table holds 768 bytes. Compose compatible
tables in order on the CPU and apply the result in one GPU pass. For
operations mixing channels, investigate [ordered color fusion](../src/gpu/README.md#ordered-color-fusion).
The existing Picture implementation combines up to eight compatible
operations per run. Preserve intermediate clamps and rounding. Stop at
spatial, temporal, plugin, branch, alpha and observable output boundaries.

At 1920 x 1200, five full RGBA reads and writes total 92.16 MB per frame.
One pass totals 18.432 MB. This is a theoretical 80% reduction in logical
pixel traffic. Actual elapsed time depends on caches, transfers and the
rest of the show. The existing animated brightness fixture uploaded
2,764,800,000 bytes for 300 steps. Repeating it on a static source with
GPU controls is a useful first test of upload reuse.

### Compatibility and measurement

- Keep frei0r parameter names, defaults, ranges and byte behavior for
  accelerated registrations. The existing additive native brightness has
  a different neutral value and formula from frei0r brightness. Native
  glow and a DLL named glow also need independent comparisons.
- Preserve explicit provider selection, errors for forced GPU requests,
  saved editor effect identities and CPU recovery for automatic effects.
  Expose compiled providers and runtime availability separately in future
  capability reports. Confirm actual execution using per-frame counters.
- Compare CPU and GPU bytes at odd sizes where supported, clipped edges,
  alpha extremes and changing source generations. Test mixed chains,
  disabled effects, recording and device loss. Never assume an arbitrary
  stateful plugin can be cached.
- Alternate trial order. Report setup, median, p95, missed deadlines,
  fallbacks, uploads and working set. Retain the full canvas, frame count
  and visual quality. The 30 FPS budget is 33.33 ms. The 60 FPS stretch
  budget is 16.67 ms.
