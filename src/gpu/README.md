# Native device lifetime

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
