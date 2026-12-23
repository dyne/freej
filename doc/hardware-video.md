# Optional live hardware decoding

Live MovieLayer input can opt in with `FREEJ_MOVIE_DECODE=vaapi`; use
`FREEJ_MOVIE_DEVICE=/dev/dri/renderD128` to select a VA-API render node.
Unset the policy or set it to `off` for the software default. This is independent
of `--gpu`. Editor media and offline decoder callers retain software decoding.
Strict static and WASM builds ignore this live opt-in and retain CPU decoding.
MovieLayer requires its live worker and is rejected by exact show exports;
recorded reference media uses the separate software editor path. Live recording
of an explicitly opted-in movie receives the staged hardware pixels.

The decoder checks the codec's FFmpeg hardware configurations and creates a
device before reading packets. Missing configurations or devices retain the
software timeline, including the first frame. Format negotiation accepts only
an offered format and otherwise chooses an offered software format. A decoded
hardware frame, rather than a device or offered format, establishes hardware
use. Live diagnostics report actual pixel format, fallback reason and staged
frame count. Unsupported policy values fail live input open.

Hardware frames pass through counted `av_hwframe_transfer_data` staging.
With an attached native GPU display, the private MovieLayer worker publishes
eligible NV12 planes without expanding them to CPU RGB. SDL's native owner
uploads a packed R8 plane texture and converts it to an RGBA texture. This is
available independently of optional GPU effects. Display-only rendering has
no full-frame downloads. Direct `feed()` calls keep their RGBA contract.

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

The supported path retains AVFrame references while copying immutable CPU
planes, then uploads those owned bytes. Hardware decoding, when available,
adds a counted `av_hwframe_transfer_data` step. Its count includes frames
decoded during seek pre-roll even if they precede the requested output PTS.
GPU resources retire only after their SDL fence completes and all consumers
release them. Decoder stop and device loss do not invalidate retained CPU
planes; recovery uses those bytes without re-feeding the source.

Qualification distinguishes actual software Vulkan upload/presentation from
the controlled FFmpeg hardware-format/transfer doubles. The doubles use real
software demux/decode/seek, then label the received frame as VAAPI and supply
an explicit reference-copy transfer implementation. They prove timeline,
transfer accounting, error handling and delayed AVFrame release, and do not
prove hardware decoding, DMA timing or external synchronization. Both prepared
FFmpeg profiles have repeatable negative VAAPI device probes on this host;
the full SDK has no hardware backends, while the Debian SDK exposes VAAPI
configurations without an available render device. Physical hardware and
direct sharing remain unqualified. This staged path is not a zero-copy path.
