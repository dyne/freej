# Plan B vector operation feasibility

Keep Cairo as the production renderer and pixel oracle. A future vector lane
can use the compositor's SDL GPU device and private sampled color targets.
Its operation recorder, coverage algorithm and pixel conversion still need
implementation and verification. The existing 64 MiB pool also rejects the
conservative full-resolution resource inventory below. This design makes no
acceleration, native Windows delivery or display claim.

Use the [composition ownership contract](plan-b-composition.md) for admission,
history, retirement and recovery. Use the [shader gate](plan-b-shader-check.md)
for the distinction between artifact checks, isolated draws and SDL integration.
This document adds only a design and synthetic CPU reference fixtures.

## Source and workload

The audit starts at `aa5e83d39f0f9d1be44cf4f95ba1de726e3a6633`.
The full-quality input keeps `live=0`, `showFps=0` and every original point.
The supplied synthetic luminance input provides a deterministic host control.
It does not establish parity with an unavailable desktop capture.

| Source | Relevant behavior |
|---|---|
| [`VectorPainter`](../src/vector_painter.cpp) and [command definitions](../src/vector_painter.h) | Cairo strokes consume the current path. Fill rectangles preserve it. Clear temporarily resets the clip. Gradients use ordered stops and `CAIRO_EXTEND_PAD`. |
| [Windows drawing callbacks](../src/windows/drawing_js.cpp) | Parse each argument into native values, limit a callback to 65,536 operations, expire its target and publish only after successful balanced completion. A caught invalid operation still rejects the transaction. |
| [Windows drawing storage](../src/windows/artwork.cpp) | Prepare private scratch on first use. A first clear avoids the old-surface copy. Convert dirty premultiplied Cairo pixels to straight alpha when a CPU frame is requested. |
| [Linux callbacks](../src/vector_draw_js.cpp) and [Cairo layer](../src/cairo_layer.cpp) | Separate host with its own atomic publication and painter state. Host equivalence requires explicit tests. |
| [Measured paths](../src/geo_path.cpp) and [path API](../src/include/geo_path.h) | Up to 65,536 measured segments. Cubic subdivision uses a 1/16-unit tolerance. These distance segments do not supply a public GPU stroke mesh or a Cairo coverage proof. |
| [Pixel helpers](../src/rgba_pixels.h) | Unassociation rounds each channel with `(premultiplied * 255 + alpha / 2) / alpha`. Zero alpha becomes zero RGB. |
| [Existing targets](../src/gpu/resources.cpp) | Targets and scratch use RGBA8 UNORM with `COLOR_TARGET | SAMPLER` on the pool's one SDL device. |

The 40 ridges each build 129 points with 128 straight segments. Each active
ridge draws a wide translucent stroke, its main stroke, a moving head of up to
six segments and a radial glow. Two larger glows precede the ridges. At full
focus and 1920 × 1200, `S = 4/3`. The three stroke widths are 13⅓, 5 1/15 and
4 pixels. The wide stroke remains present. The source uses Cairo's default
butt cap, miter join and miter limit 10. Its full-quality callbacks use the
identity transform and the surface clip. They contain no mask blur. A glow is
a radial gradient inside a rectangle.

A JavaScript recorder evaluated the unchanged definitions once in a mocked
layer host, then observed all 300 and 600 indexed sample times without
rasterizing them. It retained three complete numeric drawing-call tapes.
The portable Windows host consumed those tapes and checked actual wrapped
Cairo calls at the original 1920 × 1200 size.
Each retained tape executes one callback. The following counts are local
observations with the frozen synthetic input.

| Time in seconds | Ridge strokes | Ridge line segments | Ridge call records | Whole callback records | Actual Cairo strokes / fills / radial gradients |
|---|---:|---:|---:|---:|---:|
| 3.5 | 120 | 10,468 | 11,320 | 11,326 | 120 / 45 / 42 |
| 5.5 | 120 | 10,477 | 11,329 | 11,397 | 127 / 45 / 42 |
| 7.5 | 119 | 10,474 | 11,321 | 11,363 | 121 / 49 / 46 |

The 900 sampled callbacks have a maximum of 12,584 drawing-call records. Their
separate maxima are 10,506 segments, 127 strokes, 678 rectangle fills and 46
radial gradients. These extrema can occur at different times. The ridge-only
maximum is 10,479 segments and 11,331 commands. The simple independent upper
bound is `40 * (2 * 128 + 6) = 10,480` segments. A short head near its starting
index uses fewer than six segments or has no drawable pair. Counting every
head as six overstates an actual sample. The scan, letters and terminal bands
must also pass admission for the complete callback.

## Coverage and construction choices

Preserve the union of coverage within one Cairo stroke. Separate strokes blend
in painter order. An independently blended rectangle for every segment changes
alpha at shared joins and self-crossings. Grouping all wide ridges before all
thin ridges also changes overlap. Keep each ridge's wide, main, head and glow
sequence intact.

Construct bounds in double precision from the retained coordinates and stroke
state. Include the miter-limited join, endpoint rule and a conservative one-pixel
coverage fringe. Intersect the resulting device-space bounds with the surface.
Keep original vertices outside the image. Clamping vertices first changes
visible slopes and joins. Skip degenerate butt segments using Cairo's rule
without dividing by their zero length. Keep duplicate points in retained input.
GPU float conversion also needs pixel evidence. Retaining doubles on CPU does
not establish that a float vertex preserves the same boundary or placement.

The following payload examples use the actual ridge-only sample at 5.5 seconds.
It has 10,477 segments, 10,357 interior joins and 120 strokes. A vertex layout
with two float coordinates, packed RGBA and four bytes of coverage metadata is
16 bytes. These are hypothetical layouts with explicit byte arithmetic.
They are not allocations observed in a GPU implementation.

| Alternative | CPU construction, commands and bytes | Feasibility decision |
|---|---|---|
| Grouped segment triangles | Two triangles per segment give 62,862 vertices and 1,005,792 bytes. One bevel triangle per join adds 497,136 bytes. The actual miter stroke can need two join triangles, giving 125,004 vertices and 2,000,064 bytes before antialiasing and intersection handling. One color draw per stroke would be 120 draws, plus 42 glow draws. | A ribbon count omits coverage union. It cannot establish a valid mesh or that draw count. Defer until joins, self-crossings and the boundary oracle agree. |
| CPU tessellation of each complete stroke | Build the widened outline, apply butt caps and limited miters, split intersections and triangulate its union. Keep every input segment and every stroke boundary. Bound a proposed mesh at 262,144 vertices and 786,432 uint32 indices, or 7,340,032 bytes per generation. An overflow selects CPU. | No audited public stroke tessellator connected to this SDL device was established from the existing dependency interfaces. Cairo and the measured-path API do not expose this mesh. No dependency is requested. CPU construction cost and mesh size remain unknown. |
| Analytic segments and joins | A proposed 64-byte segment record needs 670,528 bytes. Proposed 32-byte join and cap records add 331,424 and 7,680 bytes. The total is 1,009,632 bytes before draw metadata. CPU work still visits every segment, handles zero length, computes adjacency and bounds, and copies records. | A distance ramp or smoothstep has no established equivalence to Cairo area coverage. One possible union-mask design needs one instanced union draw and one color application per stroke, plus 42 glow draws, or at least 282 draws for these ridges. It also needs 120 mask clears. Exact union, mask precision and blend support remain unverified. |

A MAX blend of segment coverage is only a candidate union rule. Overlapping
partial pixel areas can have a different union than their maximum. A correct
implementation must resolve that case before using the analytic lane. Ordinary
multisample rasterization likewise supplies no automatic Cairo parity. Any MSAA
target, resolve target or extra coverage texture needs its own format query,
byte reservation and parity test.

For each untransformed radial light, the conservative raster rectangle is
`[floor(x-r), ceil(x+r)) × [floor(y-r), ceil(y+r))`, clipped to the surface.
At 5.5 seconds the 600-pixel-radius light at `(960,536)` has at most 1,363,200
pixels in that rectangle. The 320-pixel-radius light has 409,600. Each of the
40 head lights has radius 20 and at most 41 × 41 pixels with fractional origin.
Their combined upper bound is 1,840,040 rectangle pixels. Overlaps remain
separate writes in their original order. This is a geometric bound, unrelated
to service time. Gradient interpolation, PAD behavior, quantization and alpha
must match the Cairo fixture. Replacing these lights with a blur changes the
operation.

## Proposed first operation subset

Every entry below is a future admission decision. Current production drawing
continues through Cairo. A valid excluded operation selects CPU for the entire
callback. Invalid API input preserves the existing exception and rollback.
No valid API range is reduced by the proposed admission subset.

| Native operation or state | Initial decision |
|---|---|
| `clear` | Admit only an explicit first whole-surface packed-color clear with proven initial painter state. Preserve the existing clear rule for alpha zero and the path-preserving clip reset. Non-clearing or inherited-history callbacks stay CPU. |
| `color`, `beginPath`, `moveTo`, `lineTo`, `stroke` | Candidate open finite polylines with solid packed ink, butt caps, miter joins and limit 10. Admit only after complete-stroke coverage parity. Coordinates retain their original precision. The initial lane requires identity transform, default surface clip and source-over state. |
| `setLineWidth`, `setLineCap`, `setLineJoin`, `setMiterLimit` | Candidate positive device-space widths up to 32 pixels with the state above. Zero width, larger valid widths, round/square caps, round/bevel joins and another miter limit stay CPU. A limited miter still needs Cairo's exact bevel transition. |
| `fillRect` | Candidate finite axis-aligned solid rectangles and rectangles painted with an admitted radial source. Preserve fractional edge coverage and any existing path. Negative dimensions remain valid CPU cases in the first lane. |
| `beginRadialGradient`, `addGradientStop`, `useGradient` | Candidate concentric circles with inner radius zero, positive outer radius and exactly three stops at 0, 0.38 and 1. Copy each packed color at its call. Match Cairo's PAD source, gradient coordinates, interpolation and 8-bit result. Other valid centers, radii, stop counts, duplicate stops or positions stay CPU. The native API permits up to 32 ordered stops. |
| `save`, `restore`, `translate`, `scale`, `rotate`, `transform` | CPU for the complete callback in this initial lane, including singular or nonuniform transform edge cases under their native validity rules. Changing transform order cannot be normalized away. |
| `clip`, `setFillRule`, `fill`, `rect`, `closePath`, `erase` | CPU for complete callbacks. Preserve winding, holes, clipping, path lifetime and clear operator semantics. A surface crop is the only clip admitted above. |
| `quadraticCurveTo`, `bezierCurveTo`, `arc`, `circle_fill` | CPU. Neither a chord nor an independently flattened curve establishes exact stroke coverage. |
| Measured `path`, `stroke(path, options)`, `trimStroke` | CPU. Preserve progress, contour breaks, offsets, copied option values and path state at each call. Identical immutable geometry may later share construction, with separate style and transform keys. The moving ridge coordinates change each sample and cannot reuse a mesh by path identity alone. |
| `setLineDash`, `setDashOffset` | CPU. Dash phase, joins, lengths and clipped endpoints need a separate oracle. |
| `beginLinearGradient`, `push_color`, `pop_color` | CPU. Preserve saved sources, their transforms and path interaction. |
| `beginGroup`, `endGroup`, `beginMask`, `endMask`, `blurMask`, Linux `effectGroup` | CPU. Preserve opacity groups, mask composition, transparent samples beyond blur bounds and nested callback effects. No whole-canvas approximation or additional blur pass is substituted. |
| Geometry aliases, SVG, text and unknown operations | CPU through the existing host implementation. Integer geometry aliases have distinct half-pixel and endpoint rules. Text and retained SVG keep their current engines. |
| Empty callbacks, retained targets, nested callbacks, promise results and unbalanced state | Keep native lifetime, publication, validation and exception behavior. Empty success preserves pixels. Same-target recursion and expired handles reject. A nested other-target callback executes once with its existing independent side effects. These cases are excluded from the initial GPU lane. |

## Retained input and whole-draw fallback

A later implementation must evaluate JS once. Record already parsed native
values at each operation call. Do not retain JS arrays, getters, coercible
objects or callback closures as a recovery recipe. Deep-copy mutable measured
paths and variable payloads at the time of use. Copy the initial matrix,
source, dash, cap, join, clip and antialias state, or reject admission when that
state has no bounded native representation. State getters and synchronous
validation keep their existing results. Resource errors and caught invalid
operations must preserve the current callback's error behavior.

This recorder does not exist in the current vector host. Much of
`VectorPainter::apply` combines validation with Cairo state and raster work.
Reusing it on scratch preserves semantics while retaining CPU raster work.
Removing that work needs a separately tested native validator and state model.
Until synchronous validation and failure behavior are proven, keep ordinary
Cairo execution. A successful call-count model cannot waive that gate.

The proposed transaction follows these rules.

1. Check build, consumer and resource prerequisites before selecting a lane.
   Exports, known CPU observers, history dependence and unrepresentable initial
   state select ordinary CPU execution from the start.
2. During the one callback, validate and retain each operation at its original
   call boundary. An unsupported valid operation switches the transaction to
   CPU. A recorder capacity limit can do the same. Consume the retained native
   prefix once on private Cairo scratch, then execute the remaining original
   operations there. Never invoke the callback or re-read its arguments again.
   This switch requires reserved scratch and proven synchronous error behavior.
   A delayed prefix error cannot replace an error at an earlier JS call site.
   If that equivalence cannot be guaranteed, use ordinary Cairo from the start.
3. Keep a sticky failure flag for invalid commands, even when JS catches their
   exception. Expire the scoped target before checking completion. An exception,
   promise result or incomplete state publishes nothing. Preserve nested
   other-target side effects according to the existing host behavior.
4. After successful completion, preflight the complete ordered tape and its
   recovery basis before any GPU submission. An excluded operation anywhere
   selects one complete CPU result. A failed geometry allocation, format query,
   command encoding or submission uses that same retained native tape on Cairo.
   It never repeats JS or an upstream filter.
5. Keep the previous logical generation visible until the private result is
   ready to commit. A successful fenced submission commits once. A later
   presentation failure reuses that generation. Loss recovery reconstructs its
   pixels from retained native inputs without a second logical commit. Keep
   old and pending tapes until the composition contract permits retirement.

Only pure native vector command application may repeat during recovery. JS
side effects, nested callbacks, input getters, source feeds and temporal
plugins never repeat. A later unsupported native operation with no complete
retained representation must enter CPU mode before invoking that operation.
An implementation that discovers such a gap after losing its recovery basis
must report an error and retain the prior generation. It cannot label stale
pixels as a successful fallback.

## Bounded payload and device capability

Charge vector data to the existing composition reservations. It does not get a
second pool or a larger cap. A hypothetical packed native command has 64 bytes
including six double arguments, opcode, count, flags and a payload offset.
The observed 12,584-command maximum requires 805,376 bytes of fixed records.
Two such tapes require 1,610,752 bytes before variable payloads and metadata.
JSON file size and C++ `sizeof(VectorCommand)` are separate quantities.

One proposed implementation limit is 15,360 fixed records per tape. Reserve at
most 983,040 bytes for each tape, plus bounded copied state and payloads, within
the composition contract's combined 2,097,152-byte metadata cap for old and
pending descriptors. Two full fixed reservations leave 131,072 bytes for all
remaining descriptor metadata. Include still/filter metadata in that remainder.
Count actual container capacity and allocator overhead separately. Enter CPU
mode before a checked addition or variable copy would exceed the reservation.
The native 65,536-operation validity limit remains unchanged.

Keep geometry, index and transfer allocations charged until their last fenced
consumer retires. Two generations of the proposed 7,340,032-byte maximum mesh,
each with a matching transfer buffer, require 29,360,128 bytes. Two generations
of the 1,009,632-byte analytic example with matching transfers require 4,038,528
bytes before aligned draw metadata. CPU construction scratch and retained
Cairo recovery surfaces also remain in the composition recovery envelope.

For a conservative one-output inventory, retain two full-size CPU still upload
entries, two vector result textures, two composition targets, two composition
scratch textures and one RGBA8 stroke-coverage texture. Each still entry owns a
texture and transfer buffer. This inventory is `11 * B`, where `B = 4*w*h`.
It assumes any additional unassociation can happen while sampling or in a
reusable charged target. A required extra target adds another `B`.

| Extent | `11 * B` before geometry and other resources | Decision under 67,108,864 bytes |
|---|---:|---|
| 1920 × 1200 | 101,376,000 | CPU. Full-quality native-size residency is not admitted. |
| 1920 × 1080 | 91,238,400 | CPU for the same inventory. |
| 1280 × 720 | 40,550,400 | The analytic example totals 44,588,928 before other resources. The maximum mesh reservation totals 69,910,528 and rejects. Smaller checked allocations need their own complete inventory. |

These are conservative payload calculations. Pitches, alignment, idle cache
entries, overlapping generations, swapchain storage and driver memory need
their own accounting. Keep the independent CPU recovery bound and both extents
through resize. A geometry cap cannot replace whole-frame admission.

The local SDK header is SDL 3.4.20. It declares sampled color-target usage,
render passes, indexed and instanced draws, format queries, sample-count queries
and resolves. The current pool creates sampled RGBA8 targets on its own device.
A future candidate must call `SDL_GPUTextureSupportsFormat` on that same live
device with `R8G8B8A8_UNORM`, `2D` and the combined `COLOR_TARGET | SAMPLER`
usage. Query every additional coverage format and sample count too. Render
into a private target, end the pass, then sample it from a distinct composition
target. Reject feedback and stale device epochs.

No same-device sampled-target draw ran in this audit. The available static
FreeJ reports `compiled=none` and `used=cpu`. Its headers and existing target
source do not establish format support or a successful driver allocation.
The isolated shader readback in the shader gate supplies no vector coverage
or SDL target-sampling result. Native Vulkan, Direct3D and Metal vector parity
remain unknown.

The existing offline SPIR-V contract pins glslang 15.2.0 and SPIRV-Tools
v2025.1. The [portable toolchain lock](../tools/gpu/portable-toolchain.json)
pins SPIRV-Cross `2021.01.15+1.4.304.1-2` and DXC `1.10.2611.19`, including
executable and library digests. Ordinary artifact checks pass without these
compilers. None of those four tools was available on the audit PATH or in the
checked local downloads tree. Their executable identities remain unverified.
No compiler, library, shader or runtime is added here. Any later candidate
needing another device, dependency or JS evaluation must reopen the design.

## CPU fixture evidence and next gate

The public [synthetic command fixtures](plan-b-vector-fixtures.json) use a
47 × 31 canvas and asymmetric packed RGBA. Each case lists a native command
tape and a deliberate mutation. Execute the tape once inside `draw` and once
through the immediate CPU API on separate identically initialized layers.
Compare every byte in both `straight` and `premultiplied` snapshots. Then run
the changed tape on a third layer and require an independent byte comparator
to reject it. Property records named `lineWidth` assign that property. Other
records call their named method with the remaining array entries.

The 14 cases cover zero-length lines, self-crossings, fractional width, miter
limits, caps, radial stops, transform order, out-of-bounds vertices, clip and
clear interaction, curves, dashes, blurred masks, glow order and an empty draw.
All 28 unchanged comparisons were exact. All 28 mutated comparisons differed
and returned the expected pixel-mismatch status. Each case retains its own
commands, exit status, complete CPU snapshots, differing channel/pixel counts,
maximum difference and first coordinate. These test fixture sensitivity and
the current CPU paths. They supply no GPU comparison.

Run the existing registered focused checks from a matching static native build.

```sh
cmake --build BUILD --parallel --target freej-script-test \
  windows-drawing-driver windows-drawing-conversion-driver gpu-windows-policy
ctest --test-dir BUILD --no-tests=error --output-on-failure \
  --output-junit vector-feasibility.xml \
  -R '^(freej-script-vector-(atomic|path)|windows-drawing-(atomic|work|cues|conversion-.*)|gpu-shader-assets|gpu-platforms-formats|gpu-platforms-windows|gpu-platforms-windows-smoke)$'
```

The audited profile executed all 14 selected CTests with zero failures or
skips. Its Windows drawing harness also preserves individual atomic, gradient,
history and conversion cases. The separate [offscreen parity gate](plan-b-vector-gate.md)
defines private texture representation, geometry lifetime, the independent
one-pixel boundary policy, recovery tests and transfer accounting. It charges
an explicit finalization workspace beyond the conditional inventory above.
Native Windows and GPU execution remain separate gates. Keep all CPU and
offline results exact throughout.
