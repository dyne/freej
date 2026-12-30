# Native device lifetime

## Multiple live outputs

Live viewports share a ready native device and its bounded upload cache. Each
attachment receives a monotonic output identity, independent of the viewport
address and SDL window pointer. The owner outlives every attached canvas; each
borrowed window claim is released before its window is destroyed. Detaching or
selecting a CPU window releases only that output, including an output that never
admitted a frame. The final owner releases resources and all remaining claims
before device destruction. Device loss still belongs to the whole device epoch.

Immutable uploads are keyed by source incarnation, generation, layout and device
epoch. Cloned lease consumers share texture storage, while distinct sources
with the same generation remain separate. Mutable Layer ownership is unchanged.
The private native `compose_live_picture` entry accepts an immutable whole-canvas
lease and uses the same planning, submission and recovery as the viewport hook.

Logical targets remain RGBA8 and are keyed by device epoch, output lifetime and
logical dimensions. History tokens cannot cross outputs, even at equal size.
Presentation additionally binds a token's output to one SDL window lifetime.
No swapchain texture is cached: every present reads that window's current pixel
dimensions and drawable format, selects a format-compatible pipeline and records
fresh scaling uniforms. A drawable resize therefore changes only that window's
presentation, while a logical resize selects a correctly sized independent
target. Other output history, clip bounds and uniforms remain independent.

The existing byte/source/output limits and fence retirement still apply; cache
eviction under pressure may require a later re-upload. Sharing does not promise
unbounded residency. Captures are explicit validation downloads, separate from
display-only work. Software Vulkan coverage establishes pixel behavior only.

When multiple GPU outputs share the device, a full output ring skips that
output's composition and presentation before CPU history materialization. The
latest frozen input and pending clear/resize survive until admission resumes;
its old committed serial, frame ID and presentation fence stay unchanged.
Other outputs still compose and present, while Context advances controllers,
the show callback and queued audio once per tick. The single-output pressure
policy remains unchanged.

An explicit CPU snapshot or mutable observation during a skipped tick resolves
that tick from its frozen inputs using the existing CPU fallback. A no-clear
consumer may explicitly materialize prior GPU history; clear/resize requires no
old history. This does not reevaluate a producer or advance the show. CPU demand
is distinct from a display-only skip.

FreeJ polls ring capacity and uses `SDL_AcquireGPUSwapchainTexture`, deferring
when it returns a null texture or the window is minimized or has zero size.
Pinned SDL 3.4.20 Vulkan still passes an unlimited image-acquisition timeout on
this path. Its default VSYNC mode may wait on vblank, and window release or
swapchain recreation can also wait internally. FreeJ preserves that mode and
the required release protocol; it does not promise a driver latency bound.
MAILBOX/IMMEDIATE are optional modes, change presentation/tearing behavior and
offer no general wait guarantee. Test-only per-output holds delay publication
of real fence completions, not the driver's execution; detach ends the injected
hold while actual fences continue gating resource retirement. Hardware stall
behavior remains unqualified.

## Live observations

The private executable runtime registers one versioned callback table before
Context creation. The library tracks attached viewports separately, so CPU and
offscreen viewports never enter the GPU owner dispatcher, including worker
threads without SDL events. Installed SDK headers, layouts and vtables do not
depend on this bridge.

Logical composition finishes before ordinary or forced FrameAccess capture.
Picture pixels are frozen under their own mutex before dispatch; expiry and
departure use the same history rules as CPU composition. An immutable consumer
materializes the logical canvas once per revision, with the original timestamp.
Viewport observations cache source incarnation and generation, independently
of timestamps, and publish correctly tagged packed BGRA leases. Existing leases
survive subsequent frames, resize and encoder detach. Last encoder detach
clears the publication without invoking virtual methods during destruction.

Mutable get_surface/coords access materializes before acquiring an SDL surface
lock and conservatively selects CPU composition for that viewport's remaining
lifetime. Its CPU result is uploaded for presentation; known CPU pixels are
returned directly to consumers. Retained raw writes and no-clear history remain
visible. When a later observation finds identical CPU surface rows it reuses
the owned result without packing another frame. Internal CPU blits bypass
dispatch through viewport-specific access guards. Observation of another GPU viewport while a surface is locked fails
explicitly. Screenshot capture uses the immutable path and leaves GPU admission
unchanged. Clear or resize followed by observation/presentation finalizes the
new logical extent even without another layer composition.

Display-only frames perform no downloads or CPU shadow composition. Validation
readbacks are explicit consumers.

## Live fallback

Explicit Vulkan selects the live window bridge before acquiring a window
surface. Unqualified auto and headless live rendering stay on CPU. The probe
reports SDL's actual selected video driver, including driver-list selection.
GPU code and runtime driver linkage remain in the executable outside libfreej.
If device creation becomes unavailable after test qualification but before a
window claim, auto retains the existing SDL window and starts CPU playback with
a bounded startup-stage reason. Forced mode still fails before playback.
This recovery does not qualify or enable production automatic GPU selection.

Every live composition freezes the complete post-filter stack before GPU
admission. CPU-only sources are copied under their producer lock; mismatched
metadata into a published allocation is rejected without rereading that storage.
Unsupported operators render the whole frame through the existing CPU blitter
from these owned snapshots, with mutable scratch for writable callbacks. No
source, filter, script callback or show tick is reevaluated. The complete CPU
result is uploaded once for presentation, preserving Picture and no-clear
history. Mutable surface consumers retain their conservative CPU route.

Queue and byte pressure select CPU before recording instead of becoming forced
driver errors. If the CPU result cannot be uploaded under the bound, that output
releases its window claim before the same window uses a surface.
An automatic route that cannot allocate or submit a frame releases its window
claim after preparing the frozen tick for CPU delivery. Device loss likewise
retains a usable committed frame or applies the single warned reset when
unsnapshotted content is lost. After successful submission, recovery uses that
committed frame or reconstructs it once from the frozen inputs. The affected
viewport stays on CPU for its lifetime, including later resize and graph
changes. A new viewport runs selection again. The shipped qualification table
is empty. Test-only eligibility exercises this retirement path.

Forced device failures remain explicit. Diagnostics report reason changes and
preserve show clocks, audio, controllers and window IDs.
SDL presentation callbacks catch exceptions and relay fatal status to the show
caller. Native detach bypasses cancelled admission dispatch and tears resources
down before destroying the borrowed window.

Thrown GPU recording/presentation/materialization failures use the same auto
recovery policy. Only GPU operations enter this exception boundary; CPU blitters,
producers and script callbacks propagate once. Recovery first uses CPU pixels of
the exact committed revision, including an encoder capture before presentation.
That complete frame must never become a previous-frame base for another blend.
Otherwise the last frozen GPU input and a known prior CPU base can reconstruct
the result without another source/filter evaluation or a healthy display readback.
Clear/resize replaces that frozen recovery input even without a new composition.
A failed clear/resize explicitly commits a fresh blank, bypassing any retained
old revision. L6 still warns once if that failure actually lost unsnapshotted old
committed content. Snapshot and mutable exposure failures either publish current
recovered pixels or report an explicit forced error; they never silently publish
an absent/stale encoder frame.

## Native color effects

`color.h` defines explicit private brightness, contrast, saturation and chroma
key operations, with an independent CPU evaluator available in every native
profile, including `FREEJ_GPU=OFF` and `FREEJ_GPU_EFFECTS=OFF`.
`render_color` rejects valid GPU requests with `gpu-effects-disabled` when the
effects switch is off, before device/resource use. No frei0r identity is mapped
to these operations; plugin-bearing inputs reject with `unsupported-effect-plugin`.
Existing plugin results and public bindings are unchanged.

Inputs have the same immutable packed native ARGB-word lease, dimensions and
64 MiB image limit as native transitions. Invalid operation IDs, malformed
images, nonfinite or out-of-range parameters reject before output allocation.
All parameter fields are validated, including fields unused by that operation.
Each operation works on encoded 8-bit RGB code values, with no linear-light,
sRGB or premultiplication conversion. Hidden RGB is processed even at alpha zero.
Brightness, contrast and saturation preserve alpha exactly. Their neutral
values are exact identity, including transparent pixels.

Brightness accepts [-1,1], neutral 0, and adds `floor(amount*255+0.5)` to RGB.
Contrast and saturation accept [0,2], neutral 1, quantized once to
`q=floor(amount*256+0.5)`. Contrast computes
`128+floor(((channel-128)*q+128)/256)`. Saturation first computes
`Y=floor((77*R+150*G+29*B+128)/256)` and then
`Y+floor(((channel-Y)*q+128)/256)`. Clamp each resulting RGB channel to [0,255].
Division in these definitions is mathematical floor, including negative values;
half ties round toward positive infinity.

Key RGB, threshold and softness accept [0,1] and are quantized to bytes with
`floor(value*255+0.5)`. Distance is the maximum absolute RGB channel difference
from the key, in code values. Pixels at or inside the threshold have coverage
zero. Outside, zero softness gives coverage 255; otherwise coverage is
`min(255,floor(((distance-threshold)*255+floor(softness/2))/softness))`.
Output alpha is `floor((input_alpha*coverage+127)/255)`; RGB is preserved even
when output alpha is zero. Threshold plus softness may exceed 255; the reachable
part of that ramp is used. There is no spill suppression or temporal state.

The shader uses integer texelFetch and the same bounded integer rules, writing
straight RGBA8 without fixed-function blending. One device-bound pipeline and
32-byte uniform layout serve every operation/parameter value. Parameter changes
do not rebuild pipelines. Owner retirement destroys the cache before the device;
retry creates a fresh cache. Display-only calls perform no downloads. Resources
and immutable uploads use the existing bounded owner ledger and consumer tokens.
These primitives do not change live rendering defaults or wire public bindings.

## Native spatial effects

`spatial.h` supplies a CPU twin for a bounded separable Gaussian blur and a
deterministic procedural source. These private operations never replace frei0r
plugins. `render_spatial` observes the same effects switch, ownership, explicit
consumer and validation-download rules as `render_color`.

Blur radius is an integer in [0,8]; larger values reject before allocation.
Radius zero is an exact copy. For radius r>0, sigma=max(r/2,0.5). The finite
one-dimensional kernel samples `exp(-d*d/(2*sigma*sigma))` for distances 0..r.
Normalize over -r..r to 16384, round each off-center coefficient to nearest
integer, then set the center coefficient to 16384 minus twice the off-center
sum. The checked table is symmetric, nonnegative and sums exactly to 16384.
Each axis computes `floor((sum(channel*weight)+8192)/16384)`, with horizontal
before vertical and a byte quantization between axes. Clamp every sample
coordinate to the nearest edge pixel, even when radius exceeds image size.
Filter straight RGBA channels independently, including RGB under zero alpha.
There is no premultiplication or transparent-black extension: edge alpha is
clamped along with RGB. This policy can reveal hidden color, deliberately.

`Picture.native("native:convolution3x3", [input], {preset: "sharpen"})`
and the `edge` preset process an immutable input at the same extent in one
pass. A custom kernel uses `{weights, bias}`. Weights are nine signed 16-bit
Q8 integers in row-major order, from top left to bottom right. Bias is a
signed 32-bit Q8 offset added once per RGB channel. The default is an
identity kernel and zero bias.

Each RGB output is `min(255, floor((max(0, bias + sum(sample × weight)) + 128) / 256))`.
An out-of-bounds sample uses the nearest edge pixel. The center pixel supplies
alpha, and hidden RGB follows the same calculation as opaque RGB. Admission
checks `abs(bias) + 255 * sum(abs(weights)) + 128 <= INT32_MAX` before any
GPU work. This bounds every product, partial sum and rounding offset, even
when positive and negative taps cancel. The scalar uses wide arithmetic
only for admission. Both shaders accumulate the accepted kernels as signed
32-bit integers and convert to display format after clamping to bytes.

`native:glow` uses four resident passes. Extract source alpha where
`max(R,G,B) >= threshold`. Below the threshold the mask ramps from zero
at `threshold - spread` to source alpha at the threshold. Extraction
rounds to the nearest byte. The two Q14 Gaussian axes clamp to the nearest
edge and quantize independently. Gain scales the resulting mask to a byte,
which becomes the alpha of the requested RGB tint. The source composites
over that tint in straight-alpha space. A zero halo alpha returns the source
byte-for-byte. Radius zero skips both axes; gain zero is exact identity.

The original source stays resident while the mask and axes alternate
between the output and one scratch texture. The final pass reads the source
and scratch and writes the output. The pool charges those allocations and
any input upload before submission. The display path needs no readback.

The procedural source accepts positive arbitrary canvas extents through 8192
per axis and the same 64 MiB image bound; it accepts no CPU frame. A blur of an
immutable frame instead obtains its dimensions from that frame, with generator
dimensions required to be zero. Both reject malformed sources and negative
clocks. The supplied nonnegative nanosecond clock gives
`phase=floor(clock/1000000) modulo 256`. The full unsigned 32-bit seed supplies
four byte lanes. At pixel (x,y), R=(x+phase+seed.byte0) modulo 256,
G=(y+phase+seed.byte1) modulo 256,
B=((floor(x/8)+floor(y/8)+phase+seed.byte2) modulo 2)*255 and A=seed.byte3.
No wall clock, random state or source callback is read. Held clocks and seek
returns reproduce bytes; a submillisecond clock change is intentionally held.

The generated blur chain draws the procedural source into the output target,
horizontal blur into the existing scratch texture, then vertical blur back
into the output. A frame-backed blur samples its immutable upload instead of
drawing a source. Zero radius needs one draw and no scratch. Both pipelines
are cached once per device epoch; parameter changes only replace uniforms.
The existing ResourcePool admits and charges target, scratch, optional download
and any source uploads before recording. Scratch remains charged while reusable
or in flight and is released on completed detach/retirement. No GPU-generated
source bytes are uploaded. Display-only chains download no bytes. Draw and
generation counters count recorded draws published after successful submission;
failed/cancelled submissions do not publish their local recording counts.

## Ordered color fusion

`fusion.h` plans at most 64 explicitly declared private chain steps. Consecutive
brightness/contrast/saturation operations combine in source order into runs of
at most 8. Longer sequences split at that bound. Chroma key, plugin, temporal,
branch, spatial and alpha boundaries stop runs on both sides. A requested
observable intermediate also ends its run. No plugin identity is inferred from
a color name, and no existing frei0r path is replaced.

The shader applies each operation's integer code-value math, including luma
rounding and RGB clamping, before proceeding to the next. Thus it preserves the
quantized intermediate values even when no intermediate texture is stored.
An eligible three-op run records one draw. Unfused test mode uses the same
per-operation shader rules with one operation per draw, ping-ponging the existing
target/scratch pair; even and odd pass counts both finish in the output target.
The single pipeline accepts a bounded operation list, so parameter changes do
not rebuild it. Actual draw sites count locally and publish after successful
submission; cancelled recordings do not change the published draw total.

Every step, source and parameter is validated before any evaluator or stateful
CPU callback executes. Explicit boundary callbacks run synchronously exactly once
in declared order, receiving an immutable frame. The callback owns its plugin,
history, branch or spatial operation. Its original callable identity is used,
including mutable closure state. Outputs must be valid immutable packed native
frames with the same dimensions and timestamp. Materialization copies them into
fresh process-unique FrameStore publications before reuse, preserving timestamp
and preventing GPU cache collisions even if a callback returns an input lease.

`chain_scalar` independently evaluates every color operation. `chain_gpu` returns
explicit CPU final/observed frames, materializing only its own submitted token
at declared run boundaries, including bound-induced splits. It releases that
token without detaching the caller's output/window, releasing sibling tokens or
waiting for unrelated output fences. `render_color_run` is the lower submitted
primitive and supports display-only tokens with no download. Unfused mode needs
one charged scratch target when a run has multiple operations; fused mode needs
only its target. The existing L5 upload, byte and fence limits still govern both.

A disabled effects build selects the complete CPU evaluation before stateful
work. Target validation precedes callbacks; GPU evaluation additionally requires
a ready native owner before callbacks. Failures
after a callback stop the chain without CPU fallback, replay or reordering;
GPU submission/materialization reasons are preserved, and callback exceptions
propagate once. A failed returned result retains completed observations and
callback counts; exceptions never trigger replay.

Native Picture render and sample use the same fusion pipeline for consecutive
resident color nodes linked by one input edge. The execution plan ends a run
at a shared or materialized output and reserves just one target for the run's
last node. It keeps keying and other operations in their original positions.
`picture_trace()` counts the logical operations in `gpuNodes` and the submitted
passes in `draws`. For comparison on the same GPU, set
`FREEJ_GPU_DISABLE_FUSION=1` before starting FreeJ.

The Picture graph reserves targets before evaluating plugins. It reuses a
target only when the previous graph value has passed its last consumer or
CPU observation and the target, scratch and readback requirements match.
Reusing a slot waits for its own submission and any same-output consumers
still pinning it, then gives the slot a new token. The graph's final value
stays reserved through observation or transfer to the history canvas.
`targetSlots` and `targetBytes` describe the graph arena, including its
scratch and readback buffers. `residentBytes` and `peakResidentBytes`
include the device's other payloads.

Picture uploads use the frozen source incarnation and generation when both
are available. The texture cache pins those uploads through submissions and
preserves unrelated frozen generations while capacity allows. Streaming
uploads recycle eligible streaming entries, and a newer generation of the
same source can recycle its own completed upload.
Unfiltered LunaSVG layers publish a stable immutable native frame for each
target raster. Placement draws retain that upload using the layer incarnation,
frame generation, layout and device epoch. Filtered SVG layers use independent
mutable inputs. Expired SVG publications release idle source textures and
transfer buffers once the upload and consumer fences have retired.
On an SDL viewport, `LunaSvgLayer.placeRaster(options)` opts into nearest
post-raster placement with straight-alpha source-over. It accepts the same
integer box, byte opacity, axis flips, quarter turns, and viewport crop as
the web option. `hitTestPlaced(x, y)` maps viewport pixels through the
current placement into the SVG bounding-box hit test. This display mode uses
its own box and sampling controls until `placeRaster(null)` restores ordinary
layer blitting. The offscreen SDL CPU path and GPU recovery use the same
geometry and byte rules. See `scripts/javascript/examples/svg-placement.js`.
Captured bytes for the same committed GPU canvas revision share an immutable
lease after its first successful readback. A forced observation leaves the
recovery seed unchanged. A later retaining consumer can promote that observed
lease without another GPU wait, map or copy. The canvas retains a seed only
through its explicit CPU recovery paths.

## Native transitions

`transition.h` is a private CPU-only contract, compiled in `freej_transition`
for every native profile. `transition_gpu.h` submits the same explicit native
operation to an admitted device; neither API selects an operation by frei0r
name or replaces a plugin. Nonempty plugin identities return
`unsupported-mixer-plugin`; the existing CPU host remains responsible for them.

Inputs are immutable packed native ARGB-word leases tagged rgba32, with positive
matching canvas dimensions, at most 8192 on either axis and 64 MiB per image.
Crossfade and the four directional wipes require exactly two inputs. Luma matte
requires a third matching image. Null/malformed leases, extra or absent inputs,
unknown operation IDs and invalid clocks reject before output or GPU allocation.
Validation creates no copied plugin string or raster. No clipping, resizing,
source advancement or implicit format conversion occurs in this primitive.

The first input is A and the second B. Clock, start and duration are supplied
integer nanoseconds, never a wall-clock read. Clock/start must be nonnegative;
duration must be positive. Progress is clamped before/after the interval, then
floored exactly to Q16: `floor((clock-start)*65536/duration)`, using bounded
integer division without overflow or an overflowing start+duration addition.
The plan owns leases and samples that progress once. Progress0 returns exact A;
65536 returns exact B, including RGB under zero alpha. All intermediates use
straight RGBA and no premultiplication or color-space conversion.

Crossfade rounds each independent channel as
`(A*(65536-progress)+B*progress+32768)>>16`. Wipes reveal B from the named
left/right/up/down edge when `coordinate*65536 < progress*axis_extent`, with
coordinate reversed for right/down. The luma matte uses encoded byte channels
`Y=(77*R+150*G+29*B+128)>>8`, ignoring matte alpha. At interior progress it
selects B when `Y*256 <= progress`, inclusively, else A. Endpoint overrides
apply even to black/white matte pixels. Wipes/mattes copy the entire selected
RGBA pixel, preserving hidden RGB and alpha exactly.

The GPU entry point returns a submitted resource token; explicit consumers own
release and optional validation download. Its fixed pipeline is cached once in
DeviceOwner, reused for animated calls, and destroyed before that device.
Retire/retry creates a fresh cache; stale generations and workers cannot use it.
No second canvas target or display-only download is required for these kernels.

## Offscreen placement primitive

The private linear dispatch table binds the actual registered callbacks and
conservatively rejects native image-filter MMX arithmetic. Exhaustive byte
pairs live in the regression test, keeping first-frame admission cheap. All four channels,
including alpha, participate; destination reads use the existing bounded
second target, never the active render attachment. ADD saturates source plus
destination; SUB saturates source minus destination; ABSDIFF takes the absolute
difference; MULT saturates the unnormalized product. Production MEAN is
registered to the ADD callback, so it deliberately performs saturated addition.
REDMASK ORs source red into destination red, then thresholds **every** destination
channel (including alpha) using inclusive `>=`. Its threshold is the live first
float converted to an unsigned byte; finite values in [0,256) are supported.
The existing final layout opacity applies after each complete operation.
Copy-only canvases reserve no second target. Opaque SDL copies draw directly
into the current canvas. Destination-reading operations sample the previous
texture and swap targets. The renderer pre-copies the previous texture for
partial coverage so uncovered pixels survive. When both geometry and scissor
cover the canvas, every fragment writes RGBA and the draw can start with
undefined target contents. History seeds and the final copy back to the
committed target retain their existing ownership. Copy-byte counters count
the actual recorded texture copies.

RGB, MULTNOR, DIV, MULTDIV2, MULTDIV4, AND, OR, XOR, RED, GREEN, BLUE,
GREENMASK, BLUEMASK, NEG, ADDB, ADDBH, SUBB, SHL, SHLB, SHR, MULB and BIN
remain on CPU with `unsupported-operation`, as do PAST/history callbacks and
unknown types/names. Selected names with custom or unqualified native callbacks
return `unqualified-linear-callback`; missing, extra or malformed parameters
return `linear-parameter`, and undefined threshold conversions return
`linear-conversion`. Admission happens before allocation or command recording.
Existing transformation/layout rejection reasons still apply. No historical
mode, frei0r identifier or public parameter contract is changed.

`plan_placement` consumes frozen values before GPU admission. It reproduces
live SDL_gfx nearest zoom/rotation as an integer inverse map on a bounding
textured quad, followed by viewport scissor. It allocates no rotated CPU raster.
Rotation uses zoom_x on both axes, including when zoom_y differs. Transformed
dimensions are centered using C++ integer division before clipping; layout fit
is applied afterward using the existing pure fit helper. The previous `hidden`
crop flag is recomputed, allowing an offscreen layer to reappear.

SDL copy preserves hidden RGB and ignores source alpha, including zero-filled
rotated corners which copy as opaque black. ALPHA ignores the input alpha and
uses the live parameter's first float bytes. SRCALPHA uses each pixel's alpha.
The final layout opacity fades the completed operator result, including alpha,
with the portable mixer's exact integer formula. Empty source/layout and wholly
offscreen coverage issue no draw. Output
extents must be positive. Nonfinite transforms, unsafe fixed-point ranges,
zoom magnitude outside [0.25,16], source/output sizes above 8192, antialiased
transforms and layout resizes select CPU with explicit reasons before mutation.
Exact fitted layout extents, including contain letterboxing, remain eligible.
Filtered layout uses SDL's distinct linear raster operation and stays on CPU.
No CPU blit, golden pixel, live route or default policy changes.

`PlacementRenderer` borrows the device inside an admitted native operation.
It records actual sampled draws to L5 resource-pool targets, with no blending
or sRGB conversion. A procedural quad needs no vertex/staging allocations;
all pixel payloads remain in the pool ledger. Shader/pipeline/sampler wrappers are released before
the operation ends; SDL defers resources still referenced by submitted work.
Targets, sources, downloads and fences retain the L5 pool lifetime. The caller
must preplan the whole frame; this primitive clears the target and supplies no
history/presentation policy. Test readbacks are explicit validation consumers.

## Qualified blend arithmetic and scratch

Before blend admission, a small synthetic SDL surface probe recognizes the
current library's actual arithmetic across narrow/odd widths and alpha edges.
Known scalar and SSE2 variants use exact floor division by 255. Scalar constant
alpha 128 averages RGB. The pinned SDL SSE2 path overwrites only blue in each
row's remaining 1–3 pixels, preserving destination red/green/alpha there; the
shader reproduces this behavior relative to clipped width. Unknown variants
preselect CPU. Qualification uses CPU surfaces, never a GPU or a user's frame.
The pinned implementation is
[SDL 3.4.20 SDL_blit_A.c](https://github.com/libsdl-org/SDL/blob/release-3.4.20/src/video/SDL_blit_A.c)
and its [integer blend macros](https://github.com/libsdl-org/SDL/blob/release-3.4.20/src/video/SDL_blit.h).
Each process retains its observed profile; CPU-feature overrides need a fresh
process, as with SDL's own feature discovery.

The historical ALPHA implementation reads a float from double parameter storage.
Frozen values are decoded through memcpy with the same bytes; nonfinite or
out-of-range float-to-byte conversions preselect CPU rather than invoke an
undefined conversion. Normal Parameter::set remains unchanged, including
values whose effective float differs from the intended UI value.

Composite admission requests one optional scratch texture per pool slot. Its
full RGBA8 payload is estimated before allocation, charged while idle or busy,
and retired with the slot's fence and consumer. Each operator copies its prior
canvas to the other texture, then samples that prior canvas while writing the
other. Final scratch content is copied to the admitted output when necessary.
Only synchronous encoding callbacks borrow scratch; no handle escapes or
read/write feedback is allowed. No CPU readback is needed for composition.

## Logical canvas and no-clear history

`HistoryCanvas` is a private native-owner state machine. Its DeviceOwner must
outlive it; one live canvas owns each output ID. `begin` freezes a pending
request and preplans every draw before reserving resources. `submit` encodes
and publishes the new token, extent, timestamp and Picture state only after
successful submission. `abort` discards only pending work. A dispatcher failure
retains the reservation for a later submit/abort, without rerunning a source.
`close` is idempotent and generation-bound. A reused output ID may remain
temporarily detached until its old fences settle; admission never waits for it.

The committed canvas is distinct from the pending target and from all swapchain
images. No-clear initializes the pending target with a raw GPU copy of the
committed texture, including hidden RGB and alpha. Clear, first use and accepted
resize start transparent. Empty no-clear stacks retain content. Picture copies
the complete raw canvas after ordinary layers. Picture departure, including
provider expiry, starts transparent before those layers, matching ViewPort's
existing CPU path. Pending Picture/resize changes cannot alter committed state.

Pool dependency pins retain a previous target until the consuming frame fence
completes, even after its original consumer releases it. Poll completes pins
before recycling slots. Two slots remain the bound; a busy dependency can yield
`queue-full`, with no GPU wait in ordinary begin/submit. All target, scratch,
upload and readback payloads remain in the shared device ledger.

Unsupported frames select CPU before drawing. `cpu_base` provides the prior
canvas once per revision, or a transparent base when clear/resize/Picture
departure discards history. Explicit CPU materialization may wait without a
list/layer/JS/audio/surface lock held. History admission rejects a canvas if
its target and a single download alone would exceed the pool limit. Under
pressure, materialization waits for the retained frame's fence and reclaims
unused scratch, idle uploads and idle target slots on that output as needed.
The committed target and inputs still in use stay pinned. When another output
uses the pool, admission leaves room for each retained or pending canvas to
download independently. Materialization preserves the other canvases'
reservations in any read order. A canvas with its own scratch can exchange
that allocation for the download after its fence signals. This accounting schedules
no transfers. A clear or resize observed before drawing can switch just that
window to CPU on queue or byte pressure, including in forced mode.
A retained CPU snapshot is
at most 64 MiB with checked dimensions. `commit_cpu` accepts an owned complete
CPU result. The next GPU frame uploads that snapshot and continues no-clear.
Validation uses explicit `capture`; display-only submissions queue no download.
Returned leases retain the caller's CanvasInput timestamp.

A cancelled command before actual submission is recoverable and leaves the
committed frame untouched. A null submitted fence still abandons the device,
as in L5. `lost(epoch)` rejects stale/duplicate notifications. A current CPU
snapshot restores history on a replacement device; otherwise it emits exactly
one operator warning for the missing committed content and marks a transparent reset. Only a
successful GPU/CPU commit consumes the reset, so aborted recovery cannot hide
or repeat it. Repeated device losses before any recovery commit keep that same
warning/reset. Stale committed epochs reject even clear/resize reservations
until loss is delivered, so late notifications cannot discard a newer pending
slot. No source callback is stored or replayed. The warning sink is
required and runs on the native owner. Tests inject logical owner loss on a
healthy software device; physical GPU/device-loss recovery is not qualified.

History costs record actual upload/download bytes, queued full-canvas copy
bytes, successful GPU/CPU commits, aborts, warnings/resets, CPU submission-record
time and explicit materialization time (including its fence wait). They are
overlapping host measurements rather than GPU execution timings. No live
rendering/default policy is enabled by this primitive.

`DeviceOwner` is private executable code. Construct, explicitly start/retry,
retire and destroy it on the native SDL thread captured at executable startup.
It owns its loader reference, properties, balanced SDL video reference, device,
and optional validation window. It never calls global `SDL_Quit`. CPU Contexts
have independent lifetimes; creating a Context does not create a GPU device.
No live GPU rendering is enabled here.

Workers may call `operate(generation, work)` or request a window claim. These
synchronous requests use the same SDL main-thread dispatcher as `SdlScreen`.
The callback checks native thread identity even if SDL runs it inline. Requests
from workers without an event subsystem, or callbacks cancelled by shutdown,
fail without calling a driver. Callback exceptions return to the submitting
stack instead of crossing SDL's C callback boundary. The owner itself cannot
move to another thread. Never destroy it from a worker waiting for the main
thread; arrange native retirement after the producer has stopped.

`uninitialized` owns no device. A successful explicit `start` creates a fresh
monotonic generation and enters `ready`. This means a device is owned; only
the separate shader self-test establishes operational readiness. An admitted
operation borrows the device for its callback only. Transient probe resources
settle before that callback returns. The epoch-bound owner resource pool is the
retained path across callbacks; its graph drains before device destruction.
Never retain the borrowed device pointer in a caller or completion callback.

`request_stop(generation)` is the worker shutdown operation. It publishes a
monotonic generation stamp without waiting or calling SDL. A stopped ready
generation reports `retiring` and rejects new operations. Existing callbacks
finish their fenced work and release resources before device destruction.
The stop stamp is never reset: a delayed older request cannot stop a replacement
or overwrite a newer stop. Admission checks both the state and supplied
generation. `start` publishes ready before rechecking stop, so a concurrent stop
cannot be overwritten by ready publication. A normal native retirement ends
in `uninitialized`; an operation/claim failure ends in `failed` after cleanup.
Only a subsequent explicit native `start`, after producers and requests settle,
can retry. A stale observation cannot qualify that replacement.

Shutdown releases the window claim, destroys the owned window, destroys the
device, releases video, unloads the extra loader reference and frees properties.
Draw-resource RAII completes before owner cleanup. The probe consumes submitted
command buffers even when submission fails, releases fences, and discards a
result stopped after submission. Device destruction precedes the owner's SDL
video shutdown. External global SDL shutdown must follow destruction of all
owners; it cannot safely cancel their lifetime contract.

`probe()` dispatches its entire owner construction, self-test and teardown to
the native thread. Concurrent probes serialize there and hold independent SDL
references; they never borrow a live Context's window or device. SDL's hardware
filter includes virtual devices and does not establish physical acceleration.

## Host and JS ordering for L5–L7

`Context::cafudda` and timeline playback reserve the JS owner, then return native
work through `script_thread::on_host`. GPU dispatch must follow that host path;
it must never reserve or enter JS from an SDL callback. The JS caller's mailbox
pumps SDL while waiting on native work. `Context::join_threaded` similarly
unlocks its worker mutex before pumping SDL, allowing a pending native window
request to finish before joining. `frame_step` presents after layer planning;
it must not submit or wait with a list, layer, JS, audio or surface lock held.

Before a future viewport releases its window or SDL video reference, stop its
GPU producers, drain admitted callbacks/fences, and retire its native owner.
Track generation on every retained texture, target and completion. A failed
claim or stopped generation cannot be reused. Window ownership, resource
retirement and native dispatch must remain valid during JS host re-entry.

The present probe/owner stays outside libfreej. On Linux with system mozjs, its
executable retains the existing mozjs dependency directly to keep environment
interposition valid. Moving GPU calls into libfreej or exposing them to SDK
consumers requires resolving the documented library-side setenv boundary first.
No GPU handle or ownership field was added to installed SDK headers.

## Immutable layer snapshots

`freeze_layers` is a private adapter for the native frame owner. Call it at the
same settled show tick as CPU composition, after JS/iterator mutations finish.
It takes the existing list then layer locks, and the blit parameter list lock
while copying parameters. These locks protect publication and removal; they do
not make unsynchronized direct SDK field writes or JS parameter writes safe.
The caller must serialize those writes through the existing frame/JS owner.
Never dispatch or submit until this function has returned and released locks.

The result contains ordered values and immutable frame leases, with no borrowed
layer, blitter, parameter or surface address. A missing/mismatched publication
has a CPU reason and no usable image key. Planning must reject such a draw
before mutation; the snapshot cannot replay arbitrary CPU blit functions.
No CPU or live GPU entry point changes behavior at this milestone.

Each private FrameStore has a process-unique monotonic incarnation which is
copied into its publications. Generation, device epoch, dimensions, stride and
the historical format tag complete the image key. Detachment clears the store
without resetting its generation. A fresh layer, even at a recycled address,
has a fresh incarnation. Transform, placement and parameter changes leave the
image key alone. Only leases need survive removal; the layer can be destroyed.

The layer publication's historical `FrameFormat::rgba32` name describes the
engine convention, not SDL's RGBA byte-array format. Native layer words use
red mask 0x00ff0000, green 0x0000ff00, blue 0x000000ff, alpha 0xff000000;
on little-endian hosts their bytes are BGRA. Snapshots preserve those bytes and
tag without conversion. An uploader must select its channel interpretation
explicitly. Placement is read through the existing private FrameAccess bridge;
the installed blitter header adds only friendship, with no member/API/ABI change.

## Source uploads

`UploadCache` is private native code used inside one admitted DeviceOwner
operation. The uploader borrows CPU row bytes only until `get` returns. It
validates identity/epoch, dimensions, format, signed byte stride, offset, total
extent and Uint32 transfer-size arithmetic before driver mutation. `first_row`
is an offset from the bounded input extent to the logical top-left; a negative
stride walks upward in memory. Padded rows and unaligned native words are safe.

All source encodings are packed to RGBA8 without premultiplication or loss of
hidden RGB. The historical rgba32 tag permits native ARGB words or explicit
RGBA bytes, with the encoding fixed for that image key; bgra32 and argb32 select
their explicit byte encodings. Unknown formats, inconsistent format/encoding
pairs and a conflicting encoding for a cached key are rejected. The caller must
publish a new generation when logical pixels or encoding change. Mutable raw
bytes cannot be relabelled with an old immutable key.

SDL transfer size/offset and input pitch are bytes. After packing, SDL's
`pixels_per_row` is the image width in pixels, and `rows_per_layer` its height.
Every content miss allocates a distinct texture and transfer buffer, maps only
that new transfer, unmaps before encoding, and submits with its own fence.
Transform-only snapshots reuse the existing texture without any upload command.
New generations never overwrite storage used by earlier queued work. Cache hits
still validate input metadata. Rejections expose an explicit CPU-planning reason.

The caller settles its draw/download work before cache destruction; upload
fences drain at the native operation boundary, without a per-frame device-idle.
The standalone upload primitive retains its versions until that boundary. In
the owner pool, completed compatible storage can be reused after every frame
consumer releases it. No live playback route or default device policy changes.
Counters use L2's duration/call shape plus actual submitted upload bytes, cache
hits and driver allocation counts; record duration measures CPU recording and
submission, not GPU completion. Readbacks are explicit test validation only.

## Bounded owner resources

`DeviceOwner::resources(epoch)` works only in a current admitted native
operation. The owner retains this graph across operations and destroys it before
the SDL device. Tokens identify epoch/output/serial, never a borrowed resource.
Encoding callbacks borrow handles synchronously; handles must not escape those
callbacks or acquire consumers outside the pool. Snapshot CPU leases remain
independent of layer deletion.

Each output has two slots. A submitted slot remains unavailable until its actual
fence signals and its consumer releases it; completed downloads remain pinned
until release. Detached outputs reject admission until their slots retire.
Encoding rejects recursive admission/submission; callback cancel/detach is
deferred only for the command currently being encoded. The owner is checked
again before submission, so a callback stop/loss cannot publish a stale frame.
Exceptions cancel the tracked command and invalidate its token.

A device-wide ledger charges source textures/staging, output textures and
download buffers, including idle reusable allocations. The default payload
budget is 64 MiB, configurable only when creating the owner pool. It is a bound
on owned payload allocations, not driver-private metadata/alignment or process
RSS. Metadata is bounded separately to 16 outputs, two slots per output, 256
draws per slot (checked before copying, including duplicates), and 256 resident
source entries. Admission validates all sources, pins current-frame cache hits,
and estimates the whole frame before driver allocation. Pressure evicts only
idle completed entries or selects CPU with a bounded reason. Rejected new
output IDs do not consume the output limit.

Poll queries fences without waiting. Source storage is reusable only after its
upload fence completes and no frame still pins it, including frames on other
outputs. A reused entry keeps its existing texture/transfer handles and receives
new immutable content. Steady changing generations therefore plateau. Resize
may allocate new sizes while keeping charged bytes within the shared budget.
There is no per-frame device-idle. Explicit drain is for shutdown or validation;
ordinary admission never waits for GPU progress.

Shutdown settles admitted work before releasing resources. Submission/wait
failure stops admission; loss invalidates all tokens and abandons completion
queries/waits. SDL wrapper handles are released once while the SDL device still
exists, then the device is destroyed. No raw Vulkan handle is retained or
released. Tests inject logical loss/failure on a healthy Mesa device; those
checks do not qualify physical-device recovery. A retry gets a fresh epoch.

Test-only completion holds query real fences but delay retirement publication.
They are absent from ordinary builds and have owned release paths. Native
retirement tests cover held completion and download consumers, shared sources,
reentrant cancellation, allocation failure, loss/retry and repeated detach.
The 512-frame changing-image case checks allocation plateau; the 10,000-frame
Mesa case checks changing generations, resize and detach with exact pixels.

The private editor offscreen path accepts immutable prepared sequence draws.
It preflights the complete timeline before preparing a request: ordinary RGB
video, nearest sampling and rational clip fades/opacity are supported; title,
artwork, show, plugin, complex mixer, Lanczos and delivery-color requests retain
the complete CPU source chain. Offline rendering keeps using CPU preparation.
Decoded images upload at source dimensions. Two separable coordinate rows per
draw preserve the CPU's double-precision sampling and distinct inverted edge
ties with O(canvas width + height) host work, rather than a painted CPU canvas.
The shader reads those rows, the source texture and the previous target; exact
integer straight-alpha arithmetic preserves hidden RGB even when alpha rounds
to zero. Opaque-black and transparent clears are separate contracts. A later
composition consumer still applies its own established alpha normalization.

The renderer pipeline is cached per device generation. ResourcePool charges
source/map uploads, target, scratch and explicit readback to its existing
64-MiB ledger. Policy preflight bounds simultaneous contributions, not the
number of sequential clips, and inactive source caches are released. Prepared
results own source and map leases, so that release cannot invalidate an earlier
result. Display-only execution allocates no readback. This offscreen boundary
does not itself change CompositionClock publication or enable a player backend.

`sequence_preview_clock` is the opt-in editor handoff. Its preparation callback
runs inside CompositionClock's existing resolve/reset/cancellation/watchdog and
audio admission. CPU fallback has a real `views` image; deferred completion has
an explicit `prepared_views` image description and no placeholder FrameLease.
The clock seals the payload and every extractable source/coordinate lease with
its request admission, then removes the mutation callback. Even an empty gap
payload carries that admission. Copies therefore remain subject to the same
consumer bound. Eligible deferred clocks admit at most two retained requests.
Default clocks, offline rendering and the current player keep their CPU path.

`EditorPreviewSession` consumes those completions on the native owner. Call
`expect(request)` before preparation, `poll()` before clock evaluate/retry,
then `submit` and `observe`/`present`. Poll queries fences without waiting and
releases completed GPU admissions. Final consumers recheck the complete
revision/epoch/time/sample identity and the session episode; seek/reload uses
the controller's existing epoch/revision changes. Old device generations reject
submission before allocating or recording work. Stop invalidates immediately
without waiting on a fence. ResourcePool retains the request admission until
both consumer release and GPU completion, including delayed presentation reads.
The final editor pass normalizes hidden RGB exactly like the existing single
source `compose_software` view; raw offscreen source rendering keeps hidden RGB.
Window ownership, controls and player selection are separate presentation work.

Optional recording uses the private `RecordingSink` and explicit `record_live`
consumer. Nothing registers a recorder automatically. The live consumer uses
the production snapshot operation, including frozen-input recovery under
canvas pressure and cached materialization shared with other CPU consumers.
It stages the logical canvas, never a swapchain image. Queue and viewport layout
admission occur before snapshot/readback. Images are immutable owned leases; audio samples are
copied with their exact half-open sample span. Integer PTS/duration use the
configured rational time base, independently of audio sample rate.
The live bridge uses library-owned `FrameAccess::capture` for its surface-lock
guard as well as production snapshots; this remains valid with shared libfreej.
Set its preflight format to `bgra32`, the existing SdlScreen lease format.

Each episode preflights dimensions, format, clock and audio before backend
open. Count (at most eight frames) and byte (at most 64 MiB) limits are fixed
before admission. File pressure returns `backpressure`: the producer retains
that tick and retries it after polling, before advancing its source. Live
pressure drops the newest whole video/audio interval and exposes a drop count
and gap in monotonic submission IDs. Poll/finish perform at most one bounded
backend operation per call; they never wait or drain a queue in an input turn.
The byte ledger charges retained image/audio vector capacities, with bounded
queue metadata; an unexpectedly oversized capture terminates the episode.
Callbacks may request cancellation, which settles after the active call before
releasing its referenced frame. Reentrant submission is rejected and nested
poll/finish do no work. Use one owner thread and keep the sink alive through calls.
Backends must return pending only before consuming any of that frame, bound
their own codec storage, and own any retained work. Completion drains the codec;
cancellation/failure releases all queued leases and closes the backend without
publication. A failed episode cannot restart or switch encoder after accepting
output. Concrete codec selection and atomic destination publication belong to
the recording adapter. Existing editor export and streaming defaults are unchanged.

`RecordingFile` is the Linux VA-API H.264/Matroska adapter used by the explicit
finite recording CLI (see `doc/native-profiles.md`). Qualification opens no
output. Its worker owns codec/mux calls and one retained frame; main-thread
polling never enters a codec. Queue and worker each admit at most 32 MiB of
image/audio allocations, plus one aligned YUV staging image. Hardware work uses
six fixed NV12 pool surfaces, async depth two, no B frames and one codec thread;
the delayed packet-identity map is bounded at 16. Geometry is fixed for the
episode. Driver-internal allocation overhead is not observable through FFmpeg.
Source snapshots remain in the compositor's separate bounded ledger.

The worker checks rational audio endpoints and scales adjacent video endpoints
to the stream time base selected by the muxer after header creation. It consumes
all delayed packets and PCM before trailer/close. Worker completion alone does
not admit publication: the sink must acknowledge a successful drain. Cancellation
before that acknowledgment unlinks even a finished temporary output. Publication
then checks inputs/cancellation again, fsyncs, and protects the final rename from
SIGINT/SIGTERM. No failed episode retries with a different encoder.
