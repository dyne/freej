# Plan B offscreen vector parity gate

Keep the current Cairo path. A future vector renderer must pass this gate
before it can supply a resident source to the compositor. The
[operation matrix](plan-b-vectors.md#proposed-first-operation-subset) defines
the proposed first subset and every CPU exclusion. This gate fixes the image
representation, ownership, comparison policy and recovery requirements.
It implements no GPU code and changes no automatic eligibility.

The [composition contract](plan-b-composition.md) owns the complete frame,
history, CPU recovery reservation and resize boundary. Vector success alone
cannot admit a composition frame. Preserve the full-quality 40-ridge input,
every JS call, every gradient and the existing show clock.

## Current integration boundary

| Current source | Consequence for a future bridge |
|---|---|
| [`FrozenDraw`](../src/gpu/snapshot.h) | Owns CPU frame leases and copied placement/filter state. It has no resident vector token. A texture handle cannot be placed in its CPU pixel pointer. |
| [`ResourcePool`](../src/gpu/resources.h) and [implementation](../src/gpu/resources.cpp) | Own device resources, fences and parent pins. `GraphTextureInput` demonstrates resident-token pinning, with at most three inputs and matching extents. It is not a general vector-layer adapter. |
| [`HistoryCanvas`](../src/gpu/history.cpp) | Publishes its committed revision after successful fenced submission. Current complete-loss behavior can clear unsnapshotted history. The stronger retained-input recovery in the composition design remains required. |
| [`PlacementRenderer`](../src/gpu/placement.cpp) and [placement fragment source](../src/gpu/shaders/placement.frag) | Read source RGBA bytes with `texelFetch` and implement admitted CPU blend arithmetic explicitly. They do not unassociate a premultiplied vector source. |
| [Windows drawing conversion](../src/windows/artwork.cpp) and [pixel helpers](../src/rgba_pixels.h) | Cairo publishes premultiplied native ARGB words. CPU consumers receive integer-unassociated straight pixels. |
| [Direct conversion controls](../tests/windows/drawing-conversion.cpp) | Use an independent rational oracle, alpha codes 0, 1, 127, 254 and 255, hidden RGB at zero alpha, padded pitches, replacements and allocation failure. |

The existing shader manifest supplies no vector coverage or vector-finalization
stage. The native runtime is Vulkan-only. Static, WASM and Windows-lite keep
their existing CPU exclusions. The local static CLI reports a compiled-out
GPU backend. SDL sampled-target behavior, vector driver parity and installed
Windows delivery remain unverified.

## Private targets and compositor consumption

The first candidate uses one `DeviceOwner` and one native owner thread. Keep
all GPU handles behind that owner. Give each logical vector generation an
immutable native tape, its source incarnation, extent, initial painter state
and a content digest. A resident token additionally carries the device epoch
and submission serial. A successful nonempty publication creates a new
generation. Empty or failed callbacks preserve the prior generation. Equal
layer names, timestamps or path identities do not permit reuse.
The initial lane has one output and one vector generation to resolve per frame.
A second output or multiple observed drawing revisions needs a separate bound
and consumer-pinning gate. Until then, those cases select ordinary CPU execution.

Use the following explicit representation for a later experiment.

| Resource | Required contents and use |
|---|---|
| Paint workspace `P` | Private 2D RGBA8 UNORM, one mip and one sample, premultiplied encoded-color bytes matching Cairo's quantized result. Clear before the first paint. Use `COLOR_TARGET | SAMPLER`. |
| Optional stroke coverage `Q` | Separate charged RGBA8 sampled color target for the selected coverage algorithm. Clear for each stroke. Its precision, union rule and blend support need their own oracle. No MAX-coverage assumption is accepted. |
| Final vector result `V` | Separate private RGBA8 UNORM sampled color target. A GPU finalization pass reads `P` and writes canonical straight RGBA bytes. Retain the old and pending `V` allocations independently. |
| Composition target and scratch | Existing pool-owned targets, distinct from `P`, `Q` and every `V`. Read the finalized vector result in its original layer position. |
| Swapchain | Borrowed presentation destination only. It never becomes vector storage, history, a sampler or a recovery basis. |

Query the exact live device for each combined format/usage and sample count.
Reject a failed or unavailable query before recording. Use the same device
that owns the compositor. No second renderer, foreign device, external texture
bridge or CPU download is part of this design.

The paint pass preserves each Cairo operation's byte result, including overlap
between separate strokes. A finalization pass alone cannot repair a different
coverage rule or intermediate blend rounding. At each final texel, convert
quantized premultiplied bytes to straight bytes with the current CPU integer
rule. Preserve alpha exactly. Zero alpha writes zero RGB. At alpha 255, copy
RGB exactly. Pack bytes as R, G, B, A in top-to-bottom rows regardless of native
word endianness. Keep encoded-color arithmetic. An sRGB target, linear-light
blend or implicit channel swizzle requires a separate exact oracle.

Finish the paint render pass before sampling `P`. Finalization writes `V`
without fixed-function blending. Finish that pass before the compositor reads
`V`. Never sample the texture currently bound as the destination. A pending
target cannot use LOAD before its contents are initialized. Disable cycling
for immutable published allocations unless the pool tracks the newly selected
physical storage and its complete lifetime.

The pinned SDL header specifies command-buffer submission order. Record paint,
finalization and composition with explicit pass boundaries on that owner.
A future integration may use one command buffer, or ordered submissions with
parent pins and covering fences. It must verify the read-after-write behavior
on the selected SDL backend. Submission order alone is not CPU completion.
No CPU fence wait is needed just to encode a later consumer. Resource reuse
still waits for its last actual consumer to complete.

The native bridge needs an explicit resident-source variant beside CPU-backed
inputs. It must carry the token, canonical byte convention, placement and the
retained CPU recovery tape. Validate epoch, extent, source generation and
representation before binding a borrowed handle inside `DeviceOwner::operate`.
Keep CPU plugin results in their own frozen leases. A known downstream CPU
filter, export, encoder, mutable surface access or unrepresentable source
selects the complete CPU frame before the GPU attempt.

## Lifetime and resource bounds

| Owner | Retain until |
|---|---|
| JS-side recorder | Callback completion or native-prefix CPU resolution. Values are already parsed and copied. Retained targets expire under the existing host rules. |
| Output bridge | Old and pending native tapes remain until the successor commits and exact recovery no longer needs the old tape. CPU observations may replace a recipe with a counted immutable CPU result. |
| Geometry arena | CPU construction scratch survives its native use. Mapped transfer bytes remain immutable through upload completion. GPU vertex/index/record buffers remain pinned through their final paint consumer. |
| Paint and coverage workspace | Final paint/finalization fence completion. A single shared workspace may serve another tick only after that completion. A busy workspace selects bounded CPU resolution instead of growing a queue. |
| Final vector token | Every composition consumer has completed, the logical generation is released and no parent pin remains. A newer presentation fence can extend its lifetime. |
| Composition token | Its logical replacement or detach, followed by final composition/presentation completion and release of its dependency pins. |
| Failed epoch | Stop admissions and release through its creating SDL device under the composition loss protocol. Uncertain submission never makes allocations reusable in a new epoch. |

A target handle's C++ scope does not bound its GPU use. Releasing a superseded
fence handle does not complete work. CPU tapes and finalized vector textures
have different retirement conditions. Do not retain an unbounded chain of
vector generations or use the latest presented image as history.

The explicit finalization target adds one `B = 4*w*h` workspace to the earlier
conditional [11B inventory](plan-b-vectors.md#bounded-payload-and-device-capability).
Two CPU still upload entries use 4B. Old and pending finalized vectors use 2B.
One paint workspace and one coverage workspace use 2B. Two composition targets
and two scratch targets use 4B. The total is 12B before geometry and other live
resources. Charge idle allocations and any old extent that has not retired.

| Extent | 12B | Additional geometry example and decision |
|---|---:|---|
| 1920 × 1200 | 110,592,000 | Exceeds the unchanged 67,108,864-byte pool before geometry. Select CPU. |
| 1920 × 1080 | 99,532,800 | Select CPU for the same inventory. |
| 1280 × 720 | 44,236,800 | The earlier analytic example adds 4,038,528 for 48,275,328 before other resources. The maximum mesh reservation totals 73,596,928 and rejects. |

This inventory assumes a single paint and coverage workspace can be reused
after their covering fence. Another overlapping workspace adds its full
allocation. CPU recovery surfaces, both extents, tape capacity and copied
metadata must also fit the composition contract's independent reservations.
Alignment and driver storage remain separately observed quantities. No pool
increase, geometry reduction or reduced-resolution vector layer is proposed.

## Whole-frame atomicity and recovery

Distinguish a prepared vector source from a committed show tick. Completing a
private vector render does not advance `HistoryCanvas::revision`. Freeze all
post-filter layers and the complete validated vector tape once. Reserve the
whole frame and its CPU recovery basis before submitting vector work. An
unsupported operation anywhere in the callback selects its complete Cairo
result and the frame-level CPU route under the initial composition contract.

A successful callback first seals its complete native source generation under
the existing drawing publication contract. CPU observations of that generation
must resolve its exact pixels. A failed callback leaves the prior source
generation visible. The GPU token is a representation of a sealed source.
It cannot publish a callback prefix or advance the show tick. Ordinary Cairo
remains required until sealing without its raster work preserves synchronous
errors and every source observation.

Clearing the vector layer does not clear the compositor's history. Apply the
composition contract's explicit whole-canvas clear or retained CPU-seed rule.
A vector clear alone cannot admit an accumulating output.

If vector submission succeeds but composition admission or encoding fails,
keep that vector resource fenced and charged. Resolve the pending tick once
on CPU from the retained native commands and frozen plugin outputs. The unused
private vector result is not a logical publication. If the composition fence
was successfully acquired, that new logical revision is already committed.
A presentation failure retries that revision or reconstructs its exact CPU
representation. Recovery cannot blend it into the old history a second time.

Follow the composition contract's sealed resize boundary. An evaluated
old-extent tick settles before the new-extent clear is acknowledged. Null,
minimized and out-of-date drawables defer presentation without discarding the
tick. Accumulating no-clear history stays CPU in the first lane. A known CPU
consumer starts on CPU. A late observer reconstructs the committed clear
revision from its retained tape and frozen sources, then reuses that CPU lease.

A synchronous validation or allocation error must preserve the JS call site's
existing behavior. The [native-validator gate](plan-b-vectors.md#retained-input-and-whole-draw-fallback)
remains mandatory. Replaying a callback, getter, nested JS operation, source
feed or stateful plugin is forbidden. Only pure application of retained native
commands and frozen post-filter bytes may run during recovery. If exact
recovery cannot be retained or allocated, report the error and keep the last
valid generation. A stale image is not a successful new result.

## Independent boundary mask and comparison policy

CPU and offline outputs stay byte-exact. The future GPU exception is limited
to at most one 8-bit code step per channel on a fixed one-pixel antialiased
geometry boundary. Build that mask independently on CPU before inspecting any
candidate GPU pixels. Bind its dimensions, native command digest, geometry
algorithm revision, initial painter state and exclusion sets in a manifest.
Retain the complete mask bytes and digest. A driver or shader error cannot
change the mask after comparison.

For an admitted identity-transform polyline, independently construct the exact
continuous stroke region from its original double coordinates, butt endpoints
and miter-limited joins. Resolve its self-intersection union. Do not reuse the
candidate's tessellated mesh, shader distance field or rendered alpha. For a
rectangle, use its original fractional rectangle directly. A pixel belongs
to the geometric boundary only if its unit cell has strictly positive covered
area smaller than one. A boundary coincident with an integer pixel edge adds
no partially covered cell. Do not dilate the mask or infer it from output
differences. The complete-polyline mask generator remains future work.

Build the union of those per-paint boundary cells in painter order. Preserve
separate stroke boundaries inside overlapping strokes. Then remove all cells
covered by exact-only exclusions. A zero-opacity paint grants no tolerance.
Any ambiguous geometric predicate rejects that fixture or operation from the
GPU subset until its independent oracle is resolved.

| Comparison region or behavior | Required result |
|---|---|
| Ordinary stroke/solid-rectangle boundary cells admitted by the fixed mask | Maximum absolute error at most one code step in each RGBA channel. Record every differing coordinate/channel and its values. |
| Interiors, background and cells outside that mask | Exact bytes. Count and report every difference, including a one-code error. |
| Placement, dimensions, clipping and edge position | Exact independent geometry and bounds. A shifted shape fails before applying the pixel mask. Pixel tolerance cannot authorize movement. |
| Canvas border rows and columns | Exact bytes. Remove them from the mask. |
| Plan B rest-state terminal bands | Exact 27 top rows and 37 bottom rows at the original 1920 × 1200 extent. Remove those bands from the mask for those reference frames. |
| Gradient interpolation, stops and interiors | Exact bytes and original order. Remove gradient-paint interiors from the mask, including overlap with another primitive's boundary. The first lane admits only the specified radial source. |
| Alpha convention, packed channel mapping and opacity semantics | Exact conversion rule and constants. A possible one-code boundary-alpha difference must arise only from admitted geometric coverage. An association, channel, opacity or source-alpha error always fails. |
| Filters, CPU barriers, unsupported clips/transforms/curves and export | Exact CPU execution with explicit fallback. The boundary exception does not apply. |

Compare isolated vector straight bytes, premultiplied bytes and complete
compositor outputs in separate stages. A match on black alone can hide a
premultiplication error. Use transparent, black, white, asymmetric opaque,
asymmetric translucent and checker backgrounds. Include raw CPU-backed hidden
RGB, alpha 0, 1, 127, 254 and 255, padded source pitch, gradient interiors,
fractional endpoints, crossings and out-of-bounds coverage. Check the original
cue frames and all 300/600 indexed outputs independently of any display run.
No mixed-effect or compositor interior receives vector-boundary tolerance.

The comparison report must retain total pixels, exact-region and mask counts,
maximum and mean absolute errors, nonzero differences, channels outside the
limit and the worst pixel coordinates. Preserve all failed coordinates in a
retrievable artifact. Report exact-region failures separately from admitted
boundary differences. A missing mask, wrong mask digest, shape mismatch,
unknown encoding, missing channels or incomplete capture fails the gate.

## Failure injection and transfer accounting

These are required future integration tests. Current CPU fixtures and portable
policies do not execute this proposed state machine.

| Injection or case | Required result |
|---|---|
| First/last invalid operation, caught invalid operation, throw, promise or unbalanced state | No new publication. Preserve the old pixels, exception behavior and target expiry. Count the callback once. |
| Tape/state-copy, CPU scratch, geometry, transfer, paint, coverage or final-target allocation failure | Resolve on CPU from retained native inputs when its reserved recovery succeeds. Otherwise return the error with the old generation intact. Record the exact failing stage. |
| Unsupported operation after an eligible prefix | Complete CPU draw without a repeated callback or argument access. Verify synchronous validation and identical final pixels. |
| Geometry cap, global byte cap or held workspace | One pending descriptor at most. Keep complete geometry or select CPU. No dropped segment, resized canvas or extra queued generation. |
| Missing combined format support, missing shader artifact or stale epoch | Reject before GPU recording. Preserve build/profile policy and exact CPU behavior. |
| Failure after vector submission but before composition submission | Retire the unused vector work after its fence. CPU-resolve the pending tick once without a logical GPU commit. |
| Composition submission returns no fence | Treat the consumed command as uncertain. Stop the epoch, abandon handles through the owner and CPU-resolve from its retained basis. Do not cancel a consumed command or wait on an absent fence. |
| Successful composition fence followed by presentation failure or loss | Keep the committed serial. Retry presentation or reconstruct that same revision without another logical commit or history blend. |
| Held completion, shared source, detach and repeated reads | Hold parent pins and immutable buffers through final use. Release the window claim before destruction. Reuse an exact CPU observation once materialized. |
| Resize, minimized drawable and teardown | Settle the evaluated old tick before resize acknowledgement. Account for both extents and actual pitches. Preserve native pacing and the audio clock. |

Future records need the following independent counters. Keep unknown fields
unknown until instrumented. The names describe a reporting contract, not new
implemented CLI fields.

| Counter group | Required fields |
|---|---|
| Evaluation and publication | Tick, callback evaluations, native commands, source/effect evaluations, vector preparations, logical commits, recovery applications and presented serial. Count attempted and successful operations separately. |
| Construction and drawing | Retained points/segments, geometry vertices/indices or analytic records, allocated capacities, geometry upload bytes, strokes, coverage draws/clears, gradient draws and finalization draws. |
| Resource lifetime | Paint/coverage/final targets, current and peak charged bytes, in-flight generations, consumer pins, fences acquired/released and retirement or abandonment by epoch. |
| Pixel transfers | Initial and changed CPU-source uploads, resident reuse, CPU fallback uploads, geometry uploads, GPU canvas copies, display downloads, explicit validation downloads and CPU observations. Keep byte totals by purpose. |
| Recovery and exclusion | CPU reason, failing stage, callback/effect repeat count, pre/post-commit state, old/new extents and reserved CPU recovery bytes. |

An admitted display-only vector frame has zero vector pixel uploads and zero
display downloads. Its geometry upload is still counted. Unchanged resident
stills upload zero bytes after a valid cache hit. Failed attempts retain all
work and transfers already submitted. Explicit validation reads belong to a
separate attributable execution. Recovering a CPU observation uses the native
tape and frozen sources, with its CPU work recorded. Do not subtract validation
bytes from a combined total to claim a download-free display run.

## Local reference evidence and decision

The [gate fixture data](plan-b-vector-gate-fixtures.json) supplements the
[operation fixtures](plan-b-vector-fixtures.json). It specifies five alpha
codes, two ordered radial lights, six backgrounds and one fractional solid
rectangle for a small independent geometry-mask control. Its mask has 44
partial-coverage cells, computed from exact rectangle/cell intersection area.
It supplies no complete-polyline mask or GPU rendering evidence.

The local protocol executes the same numeric paints through callback and
immediate Cairo APIs, compares both isolated alpha representations and captures
the actual CPU mixer output on each background. A channel exchange preserves
alpha and geometry while requiring a pixel mismatch. The small boundary
policy controls separately test an unchanged image, an admitted one-code
boundary error, a rejected two-code boundary error, a rejected interior error,
an excluded-boundary error, a shifted shape, a changed mask and a truncated
capture. These are comparison-policy and CPU fixture controls only.

The current CPU gate checks all 14 operation fixtures with 28 exact comparisons
and 28 expected mutation rejections. Six background cases add 18 exact layer
and mixed-frame comparisons, 18 channel-exchange rejections and 30 alpha-code
witnesses. The fractional-rectangle CPU case adds two exact comparisons and
two rejected position mutations. All 11 boundary-policy controls pass. Two
controls accept the unchanged and permitted one-code boundary cases. Five
reject pixel errors and four reject invalid capture metadata or shape.

The feasibility decision remains CPU for the full-size show. A later opt-in
small-image experiment could reuse the single SDL device after the native
validator, retained-input fallback, coverage oracle, finalization pass,
resident-source bridge, complete resource reservation and physical-device
checks all pass. Each stage currently remains unimplemented or unverified as
identified above. No second device, new dependency or repeated JS evaluation
is needed by this design. If one becomes necessary, stop and reopen the scope.

Follow the existing [hardware runbook](gpu-benchmarks.md) only on a separately
authorized physical host. The [shader gate](plan-b-shader-check.md) keeps the
software diagnostic separate. Actual SDL draws, driver identity, installed
Windows delivery and full-quality display behavior require their own evidence.
No correctness result here supplies a timing or acceleration conclusion.
