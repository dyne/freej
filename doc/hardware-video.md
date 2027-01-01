# Optional hardware decoding for playback

Native playback uses software decoding by default. On Linux, set
`FREEJ_MOVIE_DECODE=vaapi` for live MovieLayer input or interactive editor playback.
Use `FREEJ_MOVIE_DEVICE=/dev/dri/renderD128` to select a VA-API render node.
On Windows, set `FREEJ_MOVIE_DECODE=d3d11va` for native movie playback, live
shows or interactive editor playback. `FREEJ_MOVIE_DEVICE` can select an adapter
by its FFmpeg adapter index, such as `0`. Leaving it unset uses FFmpeg's default.
Set the policy to `off` to use software. The decoder setting is independent
of `--gpu`. Strict static builds, WebAssembly, editor indexing and offline delivery
retain software decoding. Live recording of an opted-in MovieLayer can receive
the staged hardware pixels.

The decoder checks the codec's FFmpeg hardware configurations and creates a
device before reading packets. Missing configurations or devices retain the
software timeline, including the first frame. Format negotiation accepts the
requested hardware format when FFmpeg offers it and can select an offered
software format otherwise. FFmpeg identifies hardware use in the returned frame.
Playback diagnostics report the decoded format, device type from the frame
context when available, staging count at the reported observation and reason.
Unsupported policy values fail when opening playback input. D3D11VA requires
a codec configuration with FFmpeg's D3D11 format and device-context support.
The Windows CI decoder-policy test exercises configuration, seek, staging
and fallback with doubles. Hardware decode on a physical Windows device
remains unverified.

Hardware frames pass through counted `av_hwframe_transfer_data` staging.
With an attached native GPU display, the private MovieLayer worker publishes
eligible NV12 planes without expanding them to CPU RGB. SDL's native owner
uploads a packed R8 plane texture and converts it to an RGBA texture. This is
available independently of optional GPU effects. Display-only rendering has
no full-frame downloads. Direct `feed()` calls keep their RGBA contract.

Interactive editor playback can publish the selected NV12 picture and its
placement map to the Vulkan compositor. The software index still selects the
frame by its original presentation timestamp. Seek preroll counts every
hardware transfer, including pictures discarded before the selected frame.
The upload budget charges the packed coded planes, their transfer buffer and
the visible RGBA target. A CPU display or observable frame request converts
the retained planes from that same frame. Filters, unsupported colour data
and geometry follow the CPU path. The offline render path uses its original
software decoder and pixel conversion.

The Windows single-movie player can hand uncropped, even-sized NV12 pictures
to SDL's Vulkan renderer when it advertises a native NV12 texture. It supplies the
range, matrix and chroma position when creating that texture. Capture, mixed
layers, software presentation and CPU filters use the CPU pixel view. A
renderer that cannot create, upload or present the texture also uses that
view. Native Windows presentation still needs physical qualification.

The plane path accepts 8-bit SDR BT.601 or BT.709, limited or full range,
with left or centered chroma reconstructed by nearest 2×2 replication.
Unspecified matrix, range and chroma use BT.601, limited range and left siting.
Unspecified primaries and transfer are treated as SDR only in the absence of
HDR/profile side data. Known BT.709, BT.470BG and SMPTE170M primaries qualify;
other gamuts, PQ/HLG, mastering/light-level/dynamic HDR, Dolby metadata and ICC
profiles retain software conversion. Negative/padded strides and odd sizes are
validated against AVBuffer extents before copying. Crops preserve the coded
plane coordinates; software fallback converts coded RGB before cropping.
The packed texture width and height are bounded to 8192; taller packed inputs
stay on software. Unsupported NV12 metadata/geometry is converted on the CPU
before GPU admission. Queue or byte-budget pressure replays the frozen frame
on the CPU. Other resource or texture creation failures follow the compositor
policy: automatic mode may recover on the CPU; an explicit driver request
reports the failed admission as an error.

Plane-copy admission also limits the combined owned planes and visible RGBA
size to 64 MiB. Valid frames above that cap or the plane-only extent limits
retain the ordinary software conversion, pixels and timeline. Positive coded
dimensions, crops, visible geometry and every row view are validated first;
malformed input remains an error before CPU conversion or plane allocation.

CPU filters disable plane admission; a filter added after decode receives a
CPU view of that same immutable frame. Public `Layer::buffer` remains null for
a plane-only publication until CPU access materializes a separate RGB view
with the same identity. Frozen GPU leases remain immutable. Paused sources
switching to a CPU screen materialize their retained planes; seek and reopen
discard pending source planes.

The GPU ledger includes packed texture + upload buffer + RGBA target, in
addition to canvas resources. Completed, unpinned entries of matching shape
can recycle; retained consumers prevent reuse. Upload counters separately count
NV12 uploads/conversion draws, bytes and recording time. Decoder diagnostics
distinguish software NV12, hardware staging and software format fallback.
No imported texture path is currently enabled.
CPU fallback validates the complete frozen stack before RGB allocation and
converts only the active raster, including stacks split into bounded batches.
An explicit layer buffer override remains separate from the canonical owned
CPU view; restoring the previous pointer preserves the unchanged publication.

Hardware input requires compatible FFmpeg, codec,
profile and driver support; GPU presentation alone proves none of these.
Runtime decoder/transfer errors remain errors, without replaying consumed
packets. No direct texture sharing or hardware acceleration is assumed.

Direct sharing is disabled with the diagnostic
`import=sdl-gpu-public-import-unavailable` and an import counter of zero.
This boundary is based on the pinned SDL 3.4.20 public `SDL_gpu.h`
(SHA256 `126b7407f5a81448a8888e435dee49a1c1c9808e6c3f4eb93a91778066b8c3e5`).
`SDL_GPUVulkanOptions` requests versions, features and extensions; it does not
adopt an existing Vulkan device. Device properties provide descriptive strings
that cannot establish underlying device identity. Texture creation exposes
allocation parameters, clear values and a debug name, with no external image,
DRM modifier or foreign-device texture import contract. SDL fences report SDL
submissions; the public GPU API has no external semaphore import/handoff.
See the public [device properties](https://wiki.libsdl.org/SDL3/SDL_GetGPUDeviceProperties)
and [texture contract](https://wiki.libsdl.org/SDL3/SDL_CreateGPUTexture);
the selected SDK header remains authoritative for this implementation.

FFmpeg's DRM frame descriptors contain PRIME object descriptors, modifiers,
layer offsets and pitches. Their EGL-compatible description is insufficient
for SDL GPU import. FFmpeg Vulkan frames carry image layouts/access, queue
families and per-image timeline semaphore values; each use must wait, signal
and update ownership correctly. None of those foreign contracts can currently
be connected through SDL's public opaque GPU device, texture and fence types.
Matching backend or device names therefore never authorizes sharing. No file
descriptors are adopted and no SDL internal handles or casts are used. A
private direct-import request is rejected before opening media or creating
a decoder device; there is no public option for an unusable capability.

The two boundaries have independent decisions:

| Boundary | Public interface and decision |
|---|---|
| Decoder → SDL GPU compositor | VA-API owns a surface on a particular `VADisplay`. Even with a DRM PRIME descriptor, SDL GPU offers no foreign allocation or modifier import and no way to match the display to the underlying GPU device. A D3D11VA frame identifies an `ID3D11Texture2D` and an array slice. SDL GPU has no entry point for either allocation type. A match would have to prove identity, sampling usage, format, plane offsets and pitches, queue transitions and both ends of a completion handoff while holding the source frame. |
| Decoder → SDL Renderer on Windows | The separate `SDL_render.h` API in the audited SDL SDK can wrap renderer-specific textures. Its D3D11 texture property has no decoder array-slice argument. Its Vulkan image and layout properties and per-frame semaphore hook do not bridge a D3D11 decoder allocation to the Vulkan renderer or supply FFmpeg's per-image timeline values and ownership exchange. The presenter creates a streaming NV12 texture and updates it with CPU planes. |
| SDL GPU compositor → FFmpeg H.264 encoder | The compositor owns the RGBA texture. The NV12 conversion packs both planes into a GPU storage buffer, then a copy pass moves the bytes into a host transfer buffer. An encoder pool has its own device, accepted allocation type, usage and format. The audited SDL GPU API exposes neither an exportable allocation and layout nor a foreign completion signal with which to transfer ownership to that pool. Vulkan H.264 export reports `video_encoder_surface_share_reason=sdl-gpu-public-export-unavailable`. |

The interface audit used the selected SDL 3.4.20 public headers and the
FFmpeg headers for Ubuntu dynamic (libavutil 58.29.100), compatibility
(59.39.100) and strict static (61.19.100). Matched Windows CI builds resolved
SDL 3.4.22 and libavutil 61.19.100 from UCRT64. A physical staged Windows
decode trial was skipped. Direct sharing remains disabled.

### Staging costs and lifetime

For hardware decode, FFmpeg stages to host memory with
`av_hwframe_transfer_data`. The decode report counts successful transfers,
including seek pre-roll, but does not measure the driver's pitch, bytes or
wait time. The decoder holds its AVFrame references while copying the selected
picture into immutable CPU planes. In the 34 × 22 seek fixture, the transfer
double records 15 calls for 12 delivered frames and releases all 15 source
references. Each delivered picture holds 1,122 bytes of active NV12 samples.

The SDL GPU upload packs the owned planes into a mapped host transfer buffer.
It copies `pitch × (coded height + ceil(coded height / 2))` bytes to an R8
texture, where `pitch` is the coded width rounded up to an even number. The
same submission samples that texture into RGBA on the GPU. The upload fixture
checks eight uploads and conversions totalling 2,016 bytes, including row
padding. Display-only playback needs no full-frame readback. The GPU lease
keeps its resources until the SDL fence and all consumers finish. Decoder
stop and device loss leave retained CPU planes valid for recovery.

Vulkan H.264 export queues a copy from GPU storage to an SDL transfer buffer.
RGBA readback uses four bytes per pixel. NV12 readback has 1.5 logical bytes
per pixel for even dimensions, with the byte stride rounded up to a multiple
of four. The oldest slot must finish before the exporter maps the transfer
buffer and copies those bytes into an owned host picture. Completion stalls
count occasions when that slot is still pending. On device loss, completed
host pictures remain valid and pending slots yield no encoder input.

The H.264 writer copies the active NV12 rows into its FFmpeg input frame,
excluding the readback padding. For nine 22 × 18 pictures, the export fixture
checks 5,346 logical readback bytes, 5,832 bytes in the transfer buffer and
host copy, and 5,346 bytes copied to the encoder input. When VA-API is chosen,
the encoder additionally stages into its own surface pool. It counts
`av_hwframe_transfer_data` calls, logical uploaded bytes and elapsed time
in the call. FFmpeg and the driver control any additional internal copies,
padding and waits.

Qualification distinguishes actual software Vulkan upload/presentation from
the controlled FFmpeg hardware-format/transfer doubles. The doubles use real
software demux, decode and seek. They label the received frame as VAAPI or
D3D11 and return a retained reference to the software frame when the decoder
requests a transfer. They check timeline, transfer accounting, error handling
and delayed AVFrame release.

An offscreen Linux check on Intel ADL GT2 exercised real staged VA-API
decode on a 320 × 192 H.264 fixture with 24 frames, two keyframes and
14 B-frames. All 31 sequential and nonmonotone selections matched the
software NV12 samples. The test recorded 101 transfers, including 70
during seek preroll. A separate set of 12 selected frames also matched
after CPU materialisation and Vulkan readback. This covers one codec,
device and seek fixture.

Separate offscreen Linux checks on the same adapter exercised VA-API
H.264 encoding of an edit and a standalone show. In a matched 17-picture
export, Vulkan readback moved 104,448 logical NV12 bytes instead of 278,528
RGBA bytes. The VA-API upload staged 104,448 active bytes. These counts
cover the application's transfers for that fixture. They cannot establish
driver-internal costs, hardware decode, or presentation performance.
See the [benchmark results](gpu-benchmarks.md#cross-platform-checks).
