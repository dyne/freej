# Plan B composition ownership and recovery

This is a design for a future integration. The current Windows host uses the
CPU mixer and SDL window surface. This document adds no device, shader, runtime
selector or automatic qualification. Native SDL composition of the Plan B show
and its display behavior remain unverified.

Use the existing SDL GPU owner as the starting point for an opt-in composition
experiment. Admit a complete frame before recording it. Keep Cairo drawing,
image decoding and CPU plugins on their existing paths. Transfer their final
immutable pixels to the same device that owns composition and presentation.
Keep unsupported frames on CPU. The first proposed scope has one output and
packed CPU-backed sources. [Decoder interoperability](plan-b-decoders.md) and
direct vector drawing have separate gates.

The [shader correctness gate](plan-b-shader-check.md) gives the existing
software diagnostic, its reproducible oracle and the Windows integration limits.
The [vector feasibility design](plan-b-vectors.md) gives the separate operation
subset, retained-input fallback and geometry payload bounds for the 40 ridges.
The [effect equivalence contract](plan-b-effects.md) distinguishes native
operations, audited still reuse and CPU plugin barriers before any future
device effect experiment.

## Evidence and source boundary

The source audit starts at `76dfd46592bcbb52e2fad902ec2d5ec3a6547e45`.
The [workload attribution](workload-attribution.md) records independent CPU
controls. Its three-sample moving-path control has 609 raster-command scopes,
three conversions and six blends. These counts describe the earlier Linux
control. They establish no Windows stage duration or GPU benefit.

Later portable Windows drawing controls preserve all 24 native-size cue frames
at 30 and 60 Hz against the eager-copy reference. The clear-first implementation
records zero scratch copies across 300 and 600 callbacks. The eager reference
records 300 and 600 copies. Fills, strokes and gradient construction remain.
Those observations establish copy removal and pixel equality within that
portable harness. Cairo raster work, straight-alpha conversion and source
uploads still need separate accounting. Native Windows delivery remains a
separate check.

| Current source | Contract used by this design |
|---|---|
| [`FrameStore` and `FrameLease`](../src/engine/frame_storage.h) | A lease owns an immutable generation. A later publish or producer destruction leaves an existing lease valid. |
| [`freeze_layers`](../src/gpu/snapshot.cpp) | Freezes post-filter pixels, placement and copied parameter bytes. A raw CPU buffer needs an owned snapshot under its producer lock. |
| [`UploadCache`](../src/gpu/upload.h) and [`upload.cpp`](../src/gpu/upload.cpp) | Keys source identity, generation, layout and device epoch. Each packed entry owns a texture and upload transfer buffer. Consumers pin its lifetime. |
| [`ResourcePool`](../src/gpu/resources.cpp) | Reserves bytes before allocation, submits fenced slots and retires only completed, released, consumer-free resources. |
| [`HistoryCanvas`](../src/gpu/history.cpp) | Preflights the whole stack, separates pending and committed tokens and publishes a revision after successful submission. |
| [`PlacementRenderer::composite`](../src/gpu/placement.cpp) | Uses ordered passes and explicit destination copies for the admitted CPU blend arithmetic. |
| [`live.cpp`](../src/gpu/live.cpp) and [`replay_cpu`](../src/gpu/replay.cpp) | Freeze before GPU admission. CPU fallback consumes those snapshots without feeding a source or calling a filter again. |
| [`DeviceOwner`](../src/gpu/device_owner.cpp) | Owns SDL handles on the native thread. Current device creation explicitly selects Vulkan and SPIR-V. |
| [`GpuBackend.cmake`](../cmake/GpuBackend.cmake), [`src/CMakeLists.txt`](../src/CMakeLists.txt) and [`GpuOptions`](../src/windows/gpu_options.h) | Strict static, WASM and Windows-lite keep their CPU gates. Windows-lite returns before the native live backend is linked. |
| [`qualification.h`](../src/gpu/qualification.h) | The shipped automatic qualification table is empty. This design supplies no entry. |

The current native live path already has GPU history and explicit snapshot
downloads. `HistoryCanvas::lost` may clear unsnapshotted history once, with a
warning, after complete loss. That behavior cannot establish exact recovery of
an accumulating Plan B canvas. The stricter admission and CPU history rules
below are proposed work. They are required before such a path can be enabled.

## One frame and one device

The owner thread runs every SDL GPU operation. A worker hands it immutable
leases and values. Layer, JS, plugin, audio and surface locks are released
before device submission, presentation, polling or any blocking retirement.
An output carries an identity independent of its window pointer. Every token
also carries the device epoch and submission serial.

```mermaid
flowchart TD
  J[One JS step and producer update] --> F[CPU effects execute once]
  F --> L[FrameLease and frozen post-effect state]
  L --> A{Whole-frame admission}
  A -->|supported and bounded| U[UploadCache on one DeviceOwner]
  U --> H[HistoryCanvas pending target]
  H --> S[Submit composition and acquire fence]
  S --> C[Commit one logical revision]
  C --> P[Sample committed target into swapchain]
  P --> R[Poll fences and retire released resources]
  A -->|unsupported or CPU consumer| CPU[CPU mixer from frozen inputs]
  CPU --> W[CPU window surface or exact offline writer]
  C -->|failure| REC[Recover from retained CPU inputs]
  REC --> CPU
```

The arrows carry ownership or commands. The swapchain is borrowed for one
presentation command. It never becomes a source texture, history owner or
cached CPU frame. SDL submission orders uploads, composition and presentation
on the one device. The native integration must verify this ordering against
the pinned SDL implementation. A fence protects every final use.

### Inputs and generations

* **Still.** Decode once through the existing public image loader. Publish an
  owned CPU lease. The first cache miss packs its logical rows into an upload
  buffer and transfers them to a sampleable RGBA8 texture. Placement and opacity
  change command values. The same image key can reuse the upload while resident.
  Eviction, a new generation or a new device epoch requires another upload.
* **Dynamic CPU drawing.** Complete one atomic Cairo callback and publish its
  straight-alpha result once. Freeze that result. A new generation gets distinct
  storage while an older upload or draw is in flight. GPU composition removes
  no Cairo path, gradient, raster or conversion work.
* **CPU plugin.** Run each applicable plugin once in the existing chain, including
  stateful and temporal plugins at zero opacity. Freeze its final result before
  admission. Only the audited immutable-still cache may reuse a plugin result
  under [its existing contract](frei0r-still-audit.md). Upload that result without
  translating plugin names into shader effects.
* **Unsupported frame.** Select the ordinary CPU path for the complete ordered
  stack. Freeze and retain any already evaluated plugin output. The CPU mixer
  uses that output once. If GPU presentation would exceed the resource bound,
  release the window claim and use its CPU surface under the established SDL
  ownership protocol.
* **History.** A clear or new logical extent starts a fresh canvas according to
  the CPU reference. A no-clear frame consumes the previous logical revision
  exactly once. That dependency is explicit and never inferred from a recently
  presented swapchain image.

Use source incarnation, content generation, width, height, stride, format,
encoding and device epoch for upload validity. An identical timestamp does not
prove identical pixels. Different sources with equal generations remain
distinct. A format or encoding conflict rejects admission. Resize, replacement,
detach and raw mutable exposure invalidate the appropriate source contract.
The existing still-filter key also includes its filter and provider provenance.

The first scope has **whole-generation damage**. Any content mutation uploads
the complete packed logical image. Placement, opacity and output drawable size
do not damage source pixels. Partial rectangles require a later independent
damage proof and synchronization design. No bounding-box guess may drop a glow,
filter border or hidden RGB value.

### Shared sampling and exact pixels

A source texture may be sampled by multiple layers on the same device. Each
consumer pins the cache entry through its final fence. Sampling and render-target
use of the same allocation in one pass is rejected. Composition targets use
`COLOR_TARGET | SAMPLER`, and each ping-pong destination is a different texture.
No handle crosses the `DeviceOwner` operation boundary.

### Resource owners and retirement

| Resource | Sole owner | Retirement condition |
|---|---|---|
| Published source pixels | Producer `FrameStore`, then shared immutable `FrameLease` holders | Final lease release. A producer may reuse storage only when no immutable reader still owns it. |
| Frozen descriptor and any raw CPU copy | Proposed output bridge | Resolution of its pending tick, explicit show cancellation or replacement after the next logical commit. A resize cannot cancel an evaluated tick. Keep recovery inputs until exact CPU bytes replace them. |
| Upload texture, transfer buffer and upload fence | `UploadCache::Entry` within the owner epoch | Upload fence completed and all consumer lifetime pins released. Only then recycle or evict the entry. |
| Target, scratch and optional download buffer | A `ResourcePool` slot | Recording cancellation before submit, or final fence completion plus logical release and zero parent/consumer pins. Idle allocations remain charged until freed. |
| Recording command buffer | Upload entry or pool slot that acquired it | Cancel before acquisition of a swapchain texture. Submission consumes the command, including an unsuccessful submission. An acquired swapchain command must follow SDL's submit/release protocol. |
| Composition or presentation fence | Owning pool slot | Retire allocations after completion of their latest covering fence. A successfully acquired newer ordered fence may replace the old fence without first polling it. The newer fence must cover all prior slot work and the added presentation read. |
| Committed and pending history tokens | `HistoryCanvas` for one output identity | Pending abort, committed replacement, close or epoch loss. Tokens identify pool ownership and never release an allocation independently of the pool. |
| Device pipelines, shaders and samplers | Native rendering helper or device cache | Release through the creating device after their commands are submitted or cancelled. SDL retains submitted references through execution. Treat their unmeasured driver footprint separately. |
| CPU history and reconstructed result | Proposed output bridge, then consumer lease holders | Replacement of the exact logical revision and final lease release. Scratch surfaces and source copies have scoped CPU owners. |
| Window and GPU claim | Existing viewport owns the window. `DeviceOwner` owns its borrowed claim | Release the claim after output detach and before viewport window destruction. The device outlives every claim and GPU resource. |
| Swapchain texture | SDL | Borrow only inside its acquired command. Never retain, cache, download or destroy it through FreeJ. |

Retain the CPU definition of channel order, straight alpha, hidden RGB, encoded
8-bit arithmetic, integer placement, cropping, scaling and layer order. The
current placement shader implements admitted operations explicitly and uses
destination samples for the corresponding CPU blend rule. A generic hardware
source-over pipeline is insufficient evidence of equality. Unsupported blend
profiles, transforms, formats and custom callbacks select CPU before recording.
Composition and offline export require exact pixels. The proposed one-code-step
vector-boundary tolerance belongs only to a separately approved vector gate.

## Explicit bounds

These are payload limits. Driver metadata, alignment, swapchain storage,
libraries, producer-owned Cairo surfaces and plugin allocations need separate
memory observations. No payload sum is an RSS measurement.

| Resource | Current limit or proposed admission rule |
|---|---|
| Device payload | Keep `ResourceStats::limit = 67,108,864` bytes, including idle cached allocations, upload buffers, targets, scratch and any validation download buffers. |
| Packed image | Validate extents and checked multiplication. The history/replay paths cap an image at 67,108,864 bytes and dimensions at 8192. Pool admission can reject a smaller image. |
| History target | Current `ResourcePool::begin` rejects a history target above half the device budget, or 33,554,432 bytes. Its total reservation can reject much smaller targets. |
| Upload entries and draws | Keep the 256-entry upload cache and 256-source GPU admission caps. Seeds and Picture inputs also consume source slots. |
| Composition ring | Use the existing two slots for the single output. A committed slot and its pending successor remain independent. Do not enlarge the ring under pressure. |
| Outputs | Current pool caps output records at 16. The initial proposed lane admits one. A second output needs a new resource and correctness gate on the same device. |
| Retained CPU input payload | Proposed bridge cap of 67,108,864 unique bytes across the pending and last committed frozen inputs together. Count shared leases once and count raw copies in full. Retain at most those two descriptors, each with at most 256 draws. |
| Frozen metadata payload | Proposed cap of 2,097,152 bytes across both descriptors, including copied names, parameter values and bounds. Check lengths before copying. Fixed container and allocator overhead remains a separately observed cost. |
| CPU recovery workspace | Proposed reservation of at most 134,217,728 bytes for bridge-owned recovery inputs and temporaries using the formula below. CPU producer and external consumer allocations remain outside this reservation. |
| Pending work | At most one unsubmitted frame descriptor for this output. No queued list of uploads, callbacks or historical recipes. On pressure, resolve the already frozen tick on CPU or propagate an allocation error. |

The one-output lane stores at most two slot fences plus 256 upload fences.
Fence replacement can temporarily own one additional newly acquired fence,
for a peak of 259 handles before releasing the superseded handle.
Successful presentation submission replaces the slot's final-use fence with
its newer covering fence, as in `resources.cpp` at the final presentation
submission. Releasing the old fence releases a synchronization handle. It does
not retire the target or its source pins. Failed or detached work stays
charged until its proper retirement. These are handle-count bounds for this
lane. They do not predict the number of driver-internal submissions.

Before a future bridge admits GPU work, inventory the old committed extent and
the pending extent separately. Keep the old descriptor and its recovery basis
in that inventory until the successor commits. A downsize cannot reduce the
charge for an old allocation that is still alive.

Use the conservative reservation
`R = S + D + H + 3*C_old + 3*C_pending + M_old + T_old + M_pending + T_pending`.
The terms have the following meanings.

| Term | Required byte accounting |
|---|---|
| `S` | Unique allocated pixel payload of every retained input lease or raw snapshot across both descriptors, including a whole-canvas CPU seed. Count vector capacity or the allocation extent, including retained padding. Shared allocations count once. This term has its own 67,108,864-byte cap. |
| `D` | Copied metadata across both descriptors, within its 2,097,152-byte cap. |
| `H` | Actual allocated payload of bridge-owned CPU history that remains alive and is not already counted in `S`. Use its own extent and pitch. |
| `C_old`, `C_pending` | For each logical extent, the largest reserved allocation for one recovery base, CPU replay surface or published output. Include its own actual row pitch times height and any larger retained capacity. A packed `4*w*h` estimate alone is insufficient for a pitched surface. |
| `3*C_old`, `3*C_pending` | Reserve a base, replay surface and published output for each extent, even during overlap. The initial lane keeps this conservative reservation when a particular copy could be avoided. |
| `M_old`, `M_pending` | Separate maximum private source-copy allocations for each replay, including the actual allocation capacity. A known CPU seed that needs no source replay has a zero replay-copy term. |
| `T_old`, `T_pending` | Separate checked upper bounds for every temporary transform allocation that can coexist within each replay. Include padding and simultaneous intermediate surfaces. An unsupported or unbounded allocation selects CPU before the GPU attempt. |

Validate products, additions, offsets and allocation capacities before copying.
Obtain each prospective pitch from a reserved surface or a verified allocator
upper bound. Unknown pitch or capacity prevents GPU admission. Keep both replay
scratch terms even when recovery is expected to run sequentially. Release a
term only after its owning allocation and dependency have actually retired.
Reject GPU admission if `R` exceeds 134,217,728, if either separate input cap is
exceeded or if an allocator/callback has no finite bound. This rule may reject a
transition that a later lifetime analysis could admit. The current bridge does
not implement it. Ordinary CPU fallback retains its existing allocation/error
behavior. External consumers own and account for leases kept after handoff.

For device payload examples, `B = 4*w*h` is the packed logical image size.
Each packed upload entry currently retains both a `B`-byte texture and a
`B`-byte transfer buffer. With `m` equally sized resident source generations,
two targets and scratch in both slots, reserve `(2*m + 4)*B`. Add any other
live resources before comparing with the device cap. A new dynamic generation
can overlap the prior one and increases `m`. Reuse is allowed only after upload
completion and all consuming fences have released their pins.

| Checked payload example | Bytes and outcome |
|---|---|
| One 1920 × 1200 canvas | `B = 9,216,000` bytes. |
| Three sources and two targets at that size, before scratch | `8B = 73,728,000`. Exceeds 67,108,864. Keep the full three-source frame on CPU. |
| The same sources with two scratch textures | `10B = 92,160,000`. Exceeds the same cap. |
| Two sources, two targets and two scratch textures at that size | `8B = 73,728,000`. Opacity composition cannot promise two-slot residency under the current cap. |
| Three sources, two targets and two scratch textures at 1280 × 720 | `10B = 36,864,000`. One overlapping dynamic generation adds `2B = 7,372,800`, for 44,236,800. This fits only if all remaining resources and recovery reservations fit too. |
| Three sources and two targets at 1920 × 1080, before scratch | `8B = 66,355,200`. Only 753,664 bytes remain. Adding even one 8,294,400-byte scratch texture rejects admission. |

The CPU recovery downsize control starts with a bridge-owned 3840 × 2160 CPU
history allocation at a 15,424-byte pitch. Its payload is 33,315,840 bytes.
The pending 640 × 360 replay surface has a 2,624-byte pitch and a 944,640-byte
payload. Set `H = C_old = 33,315,840`, `C_pending = 944,640`, `S = 921,600`,
`D = 4,096`, `M_pending = 921,600` and all other scratch terms to zero.
The retained old input set is empty because this old revision already has exact
CPU history. The pending packed input accounts for `S`.
Then `R = 137,944,576` bytes, so this transition selects CPU. The obsolete
current-extent-only expression would report 5,533,696 bytes and wrongly admit
it. Treating both canvases as packed would undercharge another 622,080 bytes.
This is a deterministic allocation control, with no GPU or timing result.

These are allocation envelopes, independent of cadence. They justify a bounded
small-image experiment. They do not establish that the full-resolution show can
become resident. Raising a cap or reducing image quality is outside this design.

## Copy and wait inventory

| Boundary | Copy or work | Wait and release rule |
|---|---|---|
| CPU publication | Existing drawing conversion, filter packing and result ownership still occur. Raw mutable sources require a packed owned snapshot. A published immutable lease can be retained without copying its pixels. | Producer locks cover freezing only. Plugin and JS execution finish once before GPU admission. |
| Upload cache miss | Pack `B` logical bytes on CPU, including explicit channel conversion when needed. Transfer `B` bytes from the upload buffer into its texture. A hit transfers zero bytes. | Upload command gets a fence. Poll for completion. Never map or overwrite storage still in use. |
| Fresh canvas or CPU seed | An explicit clear starts blank. A whole-canvas CPU seed requires its own upload and a retained immutable lease counted in `S`. | Reserve the entire frame before encoding. A clear has no prior history wait. Seed recovery returns the exact retained CPU bytes. |
| GPU no-clear history in existing code | Copy the previous `B`-byte target to the new target. Pin the parent token through the consuming fence. | Same-device command order and a final fence protect reads. The stricter initial lane selects CPU for accumulating history. |
| Each destination-reading blend | Copy the preceding `B`-byte canvas to the alternate texture, then draw the layer while sampling the preceding canvas. Copy a further `B` bytes back if the final result resides in scratch. | The ordered command buffer contains the dependency. No CPU fence wait is needed just to encode these passes. |
| Picture override in existing code | Copy the whole Picture texture to the target after the normal stack. | Source stays pinned until its consuming fence completes. Picture graph execution is outside the initial lane. |
| Presentation | Draw a sampled committed target into the acquired swapchain texture using fresh output-size values. There is no CPU canvas upload on an admitted composition hit. | Swapchain acquisition and submission may block inside SDL or the driver. The presentation fence extends target lifetime through its final read. |
| CPU fallback | CPU replay copies a history base when needed, privately copies each source for writable blitters and publishes an owned result. A CPU window path copies that result to the window surface. Existing scaling/presentation still occurs. | Use frozen plugin outputs. Release GPU claim before CPU window use. No callback retry. |
| Explicit validation capture in existing code | Download `B` bytes into a transfer buffer, copy mapped bytes, convert RGBA bytes to native words and publish a CPU lease. | Materialization can wait for composition and download fences. These reads have their own counters and never count as display work. |
| Retirement and shutdown | Release completed buffers, targets, fences and claims through their owning device. | Poll during playback. Drain only at explicit lifecycle boundaries. No busy spin and no wait while holding producer, JS or audio locks. |

Current `SDL_AcquireGPUSwapchainTexture` use does not imply a finite driver wait.
The pinned Vulkan implementation and default VSync can wait internally.
Window release and swapchain recreation can also block. Physical completion,
scanout and cancellation latency require native validation. Preserve the
existing deadline scheduler and audio master. A successful present does not
authorize another fixed sleep or a second pacing loop.

## History and fallback walkthroughs

The proposed admission rule retains the last committed frame's complete
post-effect inputs until its successor is committed or a CPU result replaces
them. Keep a pending descriptor separate. Commit serials advance once after
successful composition submission. Presentation retries sample that same
serial. Fence completion controls reuse. A failed presentation cannot make a
committed frame into an old base to be blended a second time.

Accumulating no-clear output uses CPU from its first such tick in this initial
lane. If it follows a clear GPU frame, reconstruct that one clear revision from
its retained post-effect inputs, then mix the new tick on that CPU base. Retain
the CPU result as the new history. Keep subsequent no-clear ticks on CPU.
This bounds recovery without a recipe chain or a display download. A later
clear frame may be reconsidered only after a new whole-frame preflight.

An opaque layer is insufficient proof of a whole-canvas replacement unless its
coverage and CPU pixel rules are established for that exact frame. The first
lane uses an explicit clear or a valid whole-canvas CPU input for that proof.
Keep that whole-canvas input itself until its successor commits, including
after a successful upload. Count its actual storage in `S` and in device upload
reservations. Its recovery basis is the retained CPU lease. A clear-frame basis
is the retained post-effect inputs composed from blank. These are distinct
bases. Never reconstruct a CPU seed from blank or infer it from its dimensions.
Here a whole-canvas seed is the completed ordered output with no later layer
composition. A CPU background followed by more layers needs its own complete
frozen composition recipe and bounds, or stays on CPU.

A submission that returns no fence gives no completion proof. The command was
consumed even if execution is uncertain. `ResourcePool::abandon` marks the pool
and upload entries abandoned. It does not mark their work completed. The native
owner stops admissions, releases that epoch's resources and claims through SDL
and destroys the device after its active native operation exits. It never
recycles those allocations into a healthy epoch or waits on an absent fence.
Driver retirement can still block under SDL's lifecycle protocol.

A logical resize is an ordered control boundary. Seal an already evaluated
old-extent tick before applying the new extent. Resolve its pending descriptor
using its reserved GPU submission or CPU composition from the frozen old inputs
and exact old history. If submission already succeeded, that tick is already
committed. Do not execute it again. A deferred or stale drawable may suppress
its presentation, while its logical pixels and timestamp remain the old tick's
result. Only then apply the CPU reference's new-extent clear and commit the
resize state. This control action does not call JS, feed a source, advance an
effect or generate another show tick.

Keep at most one resize intent while that boundary settles. Process subsequent
control events after it. Do not replace an unresolved evaluated descriptor with
a newer size. A failure resolving the old tick aborts the resize acknowledgement
and propagates the error with the prior valid history. If a callback changes
size in a way that cannot provide this sealed boundary, choose ordinary CPU
before GPU admission. New ticks use the new extent only after the boundary.
Old leases and in-flight resources retain their original sizes and epochs.
Presentation always rereads the current drawable. Null or out-of-date drawable
state defers presentation and cannot discard a logical tick or relabel its
pixels. This stricter resize protocol is proposed work.

| Case | Required future walk and invariant |
|---|---|
| W1, first still frame | Freeze the lease and clear intent, reserve both byte envelopes, upload on a miss, encode and submit. Commit once, present and retain the frozen input. Poll without a display download. |
| W2, opacity or placement change | Reuse the same source generation and texture if resident. Freeze new command values. Preserve ordered alpha and destination copies. Pixel equality decides support. |
| W3, dynamic source with CPU plugin | Execute the producer and every applicable plugin once. Freeze the final result. Admit a distinct upload generation, or select CPU when old generations prevent reservation. Allocation or submission failure consumes the frozen result. |
| W4, failure during preflight or partial upload | Keep the previous logical revision. Cancel any unsubmitted command. Already submitted uploads keep their upload fences and remain charged until retirement. CPU-compose the pending tick from its frozen inputs. Never rerun JS or the plugin to obtain those bytes. |
| W4b, composition submission returns no fence | Submission consumed the command. Do not cancel or reuse it. Do not publish the pending GPU token or wait on an absent fence. Invalidate the affected epoch through the device owner, abandon its pool handles and retire the device under SDL's release protocol. CPU-resolve the pending tick once from its frozen inputs and retained clear/seed basis. Commit that logical tick once on CPU. Keep the previous valid revision until this succeeds. |
| W5, successful composition submission followed by failure | A valid acquired fence establishes the new committed serial. If only presentation fails and the device survives, retry presentation of that token. For device loss, recover the same logical revision from its retained basis. Compose an explicit clear frame from blank or return its retained CPU seed. Recovery changes the pixel representation without another logical commit or blend. |
| W6, accumulating history | Reconstruct the prior clear revision on CPU when necessary, then apply the pending no-clear contribution once. Retain the completed CPU canvas. Future failure preserves that canvas. GPU-only accumulated history without an exact CPU recovery basis is ineligible. |
| W7, detach with in-flight consumers | Stop new admissions for the output. Cancel recording slots, mark submitted slots released and detach their output identity. Keep source and parent pins until their final fences. Release the borrowed window claim before destroying the window. Other owners' leases remain valid. |
| W8, logical and drawable resize | Follow the sealed resize boundary above. Resolve every evaluated old-extent tick once before applying the new logical clear. Count both extents, pitches, retained inputs and replay scratch before admission. Keep old resources through their final covering fences. A stale drawable only defers presentation. Failed replacement leaves the old revision valid until the new logical CPU result is committed. |
| W9, CPU consumer known before admission | Choose CPU for the whole tick, including exports, encoders and mutable surface access. Give consumers an owned result with the correct generation and timestamp. Optional presentation upload is counted separately and obeys the cap. No GPU display download is needed. |
| W10, CPU consumer arrives after GPU commit | Recover the exact committed revision from its retained clear inputs or retained whole-canvas CPU seed. Cache that CPU lease for repeated reads. Mutable access then selects the conservative CPU route. An explicit shader-validation request can use the separate download lane. |
| W11, device loss | Invalidate every GPU key and token from the failed epoch. Recover from the retained clear/seed basis or known CPU history. Keep CPU state and show/audio clocks. Retire or abandon handles through the owner. Future recreation gets a new epoch on the same single-device architecture. |
| W12, pressure, minimized window or missing drawable | Keep one pending frozen descriptor. A null drawable defers presentation of the committed revision. Resource pressure resolves the pending logical tick on CPU. It cannot append uploads to an unbounded queue or advance the producer again. |
| W13, unfreezable source or recovery allocation failure | Select ordinary CPU before GPU work when freezing is unsupported. If an already evaluated tick cannot be retained or its reserved CPU recovery cannot be allocated, propagate the error and keep the last valid committed revision. Do not display stale pixels as a successful new tick. |

W5 reconstruction repeats only pure composition over owned post-effect bytes.
It never invokes a JS callback, source feed, temporal filter, stateful plugin or
custom blitter with external side effects. GPU eligibility requires an audited
CPU composition oracle for the selected operations. A callback whose effects
cannot be isolated selects ordinary CPU execution before the GPU attempt.

The existing complete-loss reset remains documented behavior of the current
native bridge. It is not accepted as preservation of prior history by this
proposed lane. If exact recovery requires a second device, a display readback
or an unbounded retained history, keep the frame on CPU and reopen the design.

Keep reasons distinct in a future report. Existing source reasons include
`byte-budget`, `queue-full`, `source-limit`, `draw-limit`, `stale-epoch`,
`encoding-key-conflict`, `target-allocation` and `submission-aborted`.
The proposed admission reasons also need to identify CPU consumers,
accumulating history, unsupported CPU replay and exhausted recovery reservation.
Those proposed labels are documentation requirements. No new diagnostic token
is implemented here. A deferred drawable is a presentation state. It cannot be
reported as a completed GPU display or a producer retry.

## Backend choice under the same constraints

| Candidate | One-device ownership and sampling | Copies, history and recovery | Current delivery boundary and decision |
|---|---|---|---|
| Existing SDL GPU | Reuses `DeviceOwner`, sampleable color targets, upload cache and fenced tokens. All proposed composition resources stay on that device. | Explicit uploads and destination copies. Existing history and CPU replay offer useful pieces. The stricter bounded recovery policy still needs implementation and native parity tests. | Best starting point for a later opt-in experiment. Current owner selects Vulkan. Static, WASM and Windows-lite stay CPU. No qualification is added. |
| SDL Renderer | Could own an SDL presentation pipeline independently. No verified texture/fence sharing contract with the existing SDL GPU owner was established in this audit. | Uploading a completed CPU canvas retains CPU composition and Cairo work. Renderer-specific blend, sampling, target, loss and history behavior need the same oracle and bounds. | Useful future presentation-only control. Introducing it alongside the GPU compositor needs a second ownership model and is deferred. |
| Direct Vulkan | Could use one separately owned Vulkan device, but bypassing SDL GPU handles has no verified public sharing contract here. | A replacement would need upload, render-target, swapchain, fence, loss and CPU recovery ownership again. Existing offscreen shader readback proves none of that integration. | Keep direct Vulkan confined to the existing isolated shader diagnostic. A production backend is outside scope. |
| Direct3D 11 or 12 and Direct2D | No verified same-device bridge to this Vulkan-only owner. Direct2D vector interop also needs explicit resource and synchronization compatibility. | Shared textures, format conversion and cross-API fences would add unverified transfers and recovery states. | Windows-native availability and packaging are unverified. Retained DXIL assets do not enable a backend. Defer. |
| Metal or OpenGL | No verified sampleable-target bridge to the current owner. SDL's potential backend coverage requires its own FreeJ runtime integration. | Each needs identical pixel, lifetime, submission, history and loss gates. Existing OpenGL or MSL material supplies no composition proof. | Keep platform support unknown for this lane. No extra library or runtime is proposed. |

The choice follows existing ownership and source evidence. It has no throughput
ranking. Keep the [physical-device qualification procedure](gpu-benchmarks.md),
the installed Windows boundary in [windows.md](windows.md) and all build/profile
tests unchanged. A future integration must prove actual draws, exact matched
pixels, bounded resources, zero display downloads and native failure recovery
before it can make an availability or acceleration claim.

## Reproduce the current source checks

Use an already configured matching native testing build. These checks require no
display, GPU driver, shader compiler or network access.

```sh
cmake --build BUILD --parallel --target gpu-windows-policy
ctest --test-dir BUILD --no-tests=error --output-on-failure \
  --output-junit composition-policy.xml \
  -R '^(gpu-configure|gpu-shader-assets|gpu-platforms-formats|gpu-platforms-windows|gpu-platforms-windows-smoke|gpu-platforms-multiply)$'
python3 -B tests/windows/test-portable-policy.py -v
```

`gpu-shader-assets` verifies the shipped manifest and rejects altered artifact
hashes, magic, stage, truncated entry points and stale source. Package controls
also reject incomplete embedded inventories and a wrong NV12 lock.
`gpu-platforms-formats` verifies retained portable variants and rejects metadata,
binding and source substitutions. The Windows parser checks preserve off/auto
CPU behavior and reject forced unavailable drivers. Smoke controls reject an
executable that prints plausible GPU text while ignoring the forced-driver
failure status. Portable package tests preserve their installed-delivery gate.
These checks do not execute the proposed ownership state machine or SDL GPU.
`gpu-platforms-multiply` is registered only when CMake is not cross-compiling.
The static musl cross profile executes the other five selected CTests.
W1–W13 are source-anchored design walkthroughs and future integration tests.
