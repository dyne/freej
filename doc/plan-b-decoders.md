# Plan B decoder ownership and future interop gates

Plan B's frozen show contains still images and vector drawing, with no movie
workload. Decoder work cannot explain its filter or vector costs. This document
records future experiment preconditions from local sources. It adds no decoder,
device integration, shader, dependency, configuration, link input or runtime
selection. Physical decoding and shared textures remain unverified here.

The audit starts at FreeJ `95d05b5f80fc77b565b5c58ee2461483d0c15fbd`.
Use the existing [hardware-video contract](hardware-video.md),
[effect and CPU-barrier rules](plan-b-effects.md) and
[composition ownership rules](plan-b-composition.md). The existing optional
live VA-API staging path is distinct from a future imported-texture path.
Static, WASM and offline software policies remain in force. Native Windows
and macOS device behavior cannot be inferred from this Linux static profile.

## Current decoded frame and CPU consumer

| Stage | Current source and ownership |
|---|---|
| Decode | [`MovieDecoder`](../src/media/movie_decoder.cpp) owns the demuxer, codec contexts, packet and reusable decoded/staged/converted AVFrames through RAII. `next` receives an actual frame before setting `DecodeReport::hardware`; merely creating a device or offering a format is insufficient. |
| Hardware staging | For an actual hardware frame, `next` calls `av_hwframe_transfer_data`, counts the transfer, copies frame properties, then consumes the staged frame. It unrefs both source and staged AVFrames after copying their content. Runtime transfer/decode errors remain errors; consumed packets are not replayed. |
| CPU raster | `State::video_frame` checks coded dimensions and crops against the open source's fixed visible geometry. It converts the coded image using `sws_getCachedContext`/`sws_scale` with `SWS_BICUBIC`, then copies cropped rows using the actual converted stride into `Frame::pixels`. This owned vector is independent of later AVFrame reuse. On little-endian hosts its words hold BGRA bytes; captures must state their explicit RGBA serialization. |
| Owned planes | When an eligible live worker requests it, validated NV12 is copied into owned CPU plane vectors in [`nv12_frame.h`](../src/media/nv12_frame.h). This retains no borrowed decoder surface. [`VideoLayer::feed`](../src/video_layer.cpp) admits planes only with the appropriate live GPU attachment and no filters. Public `feed` retains its CPU contract; a later CPU consumer materializes that same publication. This is staging and upload, not direct import. |
| Clock and selection | Windows `Source::pump` in [`playback.cpp`](../src/windows/playback.cpp) moves owned decoded frames into a bounded picture queue, with bounded decode work per tick. `ShowHost::State::render` selects the newest picture due at `max(0, clock-start_time)` on the layer's local movie timeline. Decoded PTS uses common microseconds, stream time-base rescaling and origin removal. Show time, local movie time, selected picture PTS and GPU completion are distinct. Audio keeps its sample clock, seek trimming and drain behavior. |
| CPU filter | On each applicable Windows render, `ShowHost::State::render` calls [`FilterChain::process`](../src/engine/filter_chain.cpp) with `double(clock)/million`, the **show clock**, then applies placement and opacity through the mixer. A selected picture can be held across several renders; filters still run for each applicable render, not once per distinct movie PTS. FilterChain packs padded rows; `Freior` provides private aligned ABI buffers. The ABI still requires multiples of eight in [8,2048]. Dynamic decoded frames do not qualify for immutable-still reuse. |
| Mixer and release | [`freej_mixer::Renderer`](../src/mixer.cpp) borrows each raster for the synchronous ordered draw. It applies the operator, then fades that completed result against the destination for layer opacity. Decoder/source/filter storage must survive that call. A future asynchronous consumer needs an owned lease and fence-based retirement instead. |

`MovieDecoder::Frame` also owns audio samples and an optional shared immutable
plane publication. A queued frame can be moved without borrowing the reusable
AVFrame. `again`, audio and end results must not expose stale plane data.
Seek flushes decoder state and discards pending source planes; reopen starts a
new source identity. Retained CPU publications must survive those operations.
When the live worker returns the same privately owned NV12 planes again,
`Layer` retains their publication while the layer still exposes the same
plane-only layout. The plane object owns normalized rows and immutable crop,
range and matrix metadata. The existing incarnation, generation and layout
key can then reuse its uploaded conversion on the same GPU device generation,
within the pool's lifetime and budget. Each output still owns its composed
target. Seek and replacement publish new planes even when the timestamp
repeats. A CPU materialization or filter result has its own publication path;
filters still run per sample at the existing processing time. Decode staging
and texture upload remain separately measured.

The CPU conversion above does not explicitly configure a matrix/range through
`sws_setColorspaceDetails`. Record the actual linked FFmpeg build and decoded
pixels as its oracle; do not infer universal color-management behavior from a
pixel-format name. The existing NV12 path has a separate audited SDR conversion
contract: BT.601/709, limited/full range, admitted chroma locations and explicit
unspecified-metadata defaults. Unsupported gamut, transfer, HDR/profile data
and formats retain software conversion as described in `hardware-video.md`.
That fallback does not establish HDR rendering equivalence.

## Common preconditions for any future surface experiment

Before opening media, record the input identity, FFmpeg binary and library
digests/configuration, requested decoder API/device selection and the configured
compositor backend/device generation. Record observed driver/adapter identity
only when established; requested names do not prove the actual decoder device.
After open/probe, record declared codec/profile/bit depth, stream time bases,
dimensions and stream metadata. On each received video frame, separately record
the actual pixel format, hardware-frame flag, frame dimensions/crops and frame
metadata. Keep values unknown until that stage observes them. Offered formats,
successful open and stream declarations do not establish actual hardware use.
The locally inspected SDK headers have libavcodec/libavformat major 63 and
libavutil major 61. Header availability proves neither an enabled backend nor a
working native platform. Record installed libraries and configuration alongside
those headers; never substitute a system FFmpeg silently.

Require a documented bridge for both memory and synchronization. The pinned
SDL 3.4.20 public GPU API has no foreign-image/modifier import or external
semaphore handoff, as recorded in [`decode_interop.h`](../src/media/decode_interop.h).
Its descriptive device strings do not establish device identity. All four
candidates below therefore have **no admitted direct-import path**. Do not cast
opaque SDL handles, use private SDL internals, create a second graphics device,
or add a backend to make a demonstration work within this change.
See the [current transfer decisions](hardware-video.md) for the separate
SDL GPU and SDL Renderer contracts and the encoder boundary.

For any separately authorized bridge, prove all of the following first:

- Keep an `av_frame_ref`/owned frame reference, its `hw_frames_ctx`, device and
  pool alive until decoder production is complete, the consuming GPU submission
  completes, and every consumer releases it. Pool entries cannot be reused when
  a presentation/history/output consumer still pins them. Bound queue count and
  bytes; pool pressure must not cause unbounded retention or waiting under JS,
  layer, audio or decoder locks.
- Preserve coded dimensions, visible crop, plane count, format, bit depth,
  subsampling, chroma siting, plane offsets, per-plane pitches and buffer bounds.
  Hardware `AVFrame::data` entries can be handles rather than CPU pointers.
  `linesize` is not proof of a mappable packed raster. CPU views must validate
  padded/negative strides and every row against owned buffer extents; never
  treat an NV12 UV plane as RGBA or use visible width as every plane's pitch.
- Record matrix, range, primaries, transfer and all relevant frame/profile/HDR
  metadata before conversion. Limited/full NV12, P010 and packed RGB are distinct
  cases. Compare exact CPU pixels at matched PTS, including borders, crop and
  channel order. Unsupported or ambiguous metadata requires the existing CPU
  path before admission, without reducing geometry or relabelling color spaces.
- Establish decoder-producer completion, consumer wait, queue/device ownership
  handoff, consumer signal and return to the decoder pool. A CPU context mutex,
  API call return, adapter name or SDL submission fence alone does not establish
  the entire external synchronization contract. Never use GPU completion as the
  audio/video presentation clock or drop samples to conceal a stall.
- Preflight all downstream CPU effects, screenshots, writers and outputs.
  Initially keep a CPU-consuming chain on CPU and upload its final owned result.
  A later mixed experiment must count any device-to-CPU staging/materialization
  and subsequent upload honestly; it cannot call that a zero-copy display path.
  Stateful effects execute once per applicable render using the host's
  prescribed clock: the Windows show clock above, including applicable
  zero-opacity frames. Repeated picture PTS does not permit suppressing a call.
  Failure after execution must not replay it.

## API-specific ownership and gaps

The local FFmpeg `hwcontext_*.h`, `frame.h` and `pixfmt.h` headers supply the
following contracts. They are source evidence, not native platform tests. Common
plane/color/synchronization requirements above apply separately to every row.

| Candidate | Local handle, device and lifetime contract | Preconditions and current decision |
|---|---|---|
| D3D11VA | `AVD3D11VADeviceContext` owns device, immediate/video contexts and video-device interfaces, releasing them with the hardware device context. Its recursive locking callbacks protect context calls and the internal staging texture, not all decoder state. Preferred `AV_PIX_FMT_D3D11` carries a texture in `data[0]` and array index in `data[1]`; it differs from legacy `D3D11VA_VLD`. Texture arrays/pool references must retain the exact slice. | Prove actual adapter/device identity, texture allocation format/plane layout, decoder completion and consumer wait/signal before slice reuse. The opt-in decoder stages frames before presentation. Windows codec/driver support, flags, native staging behavior and cross-API sharing await physical tests. |
| DXVA2 | `AVDXVA2DeviceContext` holds an `IDirect3DDeviceManager9`; frames use fixed-size `IDirect3DSurface9` pools. `AV_PIX_FMT_DXVA2_VLD` exposes the surface in `data[3]`. The header explicitly allows drivers requiring decoder destruction before pool surfaces; `decoder_to_release` supports that ordering. | Prove the manager's actual device, surface format/pitch and legal read/access completion, plus a supported bridge to the compositor before considering sharing. Do not reinterpret a D3D9 surface as a D3D11/Vulkan texture. Windows pool/reset/synchronization behavior and a bridge are unknown. Keep CPU decode/conversion; no DXVA2 selection or link library is introduced. |
| VA-API | `AVVAAPIDeviceContext` holds `VADisplay`; `AVVAAPIFramesContext` describes attributes and `VASurfaceID` pools. Hardware frame handles and any mapped/exported planes require their owning AVFrame and display to stay valid. Existing `HardwareDecode::prepare` checks the codec's VAAPI device configuration and format negotiation. | A future share must prove the selected render node/device, surface completion, actual plane offsets/pitches, export descriptors/modifiers where relevant and an import/wait/signal bridge. None is supplied by SDL's public API. The existing optional live path stages using `av_hwframe_transfer_data`, then owns CPU pixels/planes; preserve its counted copies and fallback. Physical VA-API execution and direct sharing remain unknown for this task. |
| VideoToolbox | `hwcontext_videotoolbox.h` permits `CVPixelBufferPool` allocation. Custom pools return AVBufferRefs holding `CVImageBufferRef`/`CVPixelBufferRef`; CoreVideo's default pool is preferred because frameworks may retain buffers. The inspected header has no device `hwctx`. Format/range/chroma/color-attachment mapping can fail or leave unspecified properties unset. | Prove the actual pixel-buffer format, per-plane row bytes/offsets and attachment interpretation; retain the buffer through decoder completion and consumer retirement. Any IOSurface/Metal texture mapping and device synchronization need a separately documented bridge; their existence is not established by this header. macOS frameworks, native callbacks, driver and SDL interoperability are unknown. Preserve software decode; add no framework or backend. |

Device loss, seek, detach, out-of-date resize and source replacement invalidate
future admission keys by source/device generation. Release private unsubmitted
work immediately; submitted work retires only after a known completion or a
documented device-loss teardown. The decoder pool must not reclaim a surface
still read by a live consumer. Preserve the last committed compositor history.
Do not retry consumed packets or repeat JS/filter callbacks as recovery.

## CPU witness and test requirements

The local reference trace uses the repository's `movie-av.mov`: twelve 80x64
pictures at 20 Hz and stereo 48 kHz audio, with timestamps and delayed audio
covered by `movie-replay-test`. A reference-only harness links the unchanged
static native library, decodes all twelve pictures through `MovieDecoder`,
passes a deliberately padded/unaligned view through the actual invert0r
`FilterChain`, then calls the production `freej_mixer::Renderer` at placement
(3,2) and opacity 128 into a padded 88x72 canvas. This does not run the JS host or
an installed Windows application. The selected components are the same CPU
decoder/filter/mixer used by the source path above.

This reference harness passes decoded PTS to time-independent invert0r only.
It witnesses pixels and ownership, not the Windows temporal-filter clock or
call cadence. A future host control must start a 20 Hz movie at show time 2 s
and render at show times 2.000, 2.010, 2.025 and 2.050 s. The selected picture
PTS should be 0, 0, 0 and 0.050 s, while a call-counting temporal filter must
receive four show-clock arguments 2.000, 2.010, 2.025 and 2.050 s. Repeat at zero
opacity and inspect plugin calls/state, since composited pixels alone can hide
missing calls. Deduplication by picture PTS, passing local movie time and
passing decoded PTS are separate negative controls. This host control is a
future specification, not an executed temporal test in the reference harness.

For each decoded picture, an independent oracle inverts RGB and preserves alpha,
then computes each placed channel as
`(filtered*128 + background*127 + 127)/255`, preserving untouched background and
padding. Bypassing the effect and swapping R/B are discriminating negative
controls. Preserve input, decoded/filter/mixed captures, PTS, coordinates,
counts, maxima, hashes and exact compilation/link commands outside Git. A video
source remains dynamic even when its effect also appears in the still audit.

[`plan-b-decoder-fixtures.json`](plan-b-decoder-fixtures.json) specifies future
ownership, metadata and failure gates. New experiment tests must be registered
with CTest only as part of a separately authorized implementation. Existing
registered checks supply the current CPU evidence. From the configured matching
static Release profile with `BUILD_TESTING=ON`, audited bundle, existing SDK
compiler on `PATH` and writable private install/test directories. Prefer the
prepared SDK's `ffmpeg`/`ffprobe` for supported media operations. The admission
and audio fixture generators also require `lavfi` and libx264/preset support.
If the SDK omits those features, put an existing compatible media-tools
directory first on `PATH` for those CTest processes only and record the selected
tools' versions and digests. No dependency installation or decoder relink is
needed. Use fixture-capable media tools for the complete selection below:

```sh
cmake --build build --parallel 8
ctest --test-dir build --no-tests=error --output-on-failure -V \
  --test-output-size-passed 10485760 --test-output-size-failed 10485760 \
  --output-junit decoder-cpu.xml --output-log decoder-cpu.log \
  -R '^(frame-ledger-equal-clock|gpu-decode-(policy|shader|planes-cpu|api|fallback|admission|interop|live)|windows-live-step-primary-clock|edit-play-audio-(output|transport)|edit-effects|mixer-reference|edit-clock|movie-replay-test|audio-(output-contention-test|collector-test|capture-test)|frei0r-(host-test|controls))$' -j 2
```

This selects 21 cases in the matching profile. Preserve individual executed
cases, uncropped verbose output and a copy of
`build/Testing/Temporary/LastTest.log` immediately after each invocation; a later
CTest run overwrites it. Verify capture sizes and absence of truncation before
using JUnit output as individual-case evidence. Distinguish controlled
hardware-format/transfer doubles from actual
hardware decoding. These CPU/policy checks establish neither imported surfaces,
physical synchronization nor native display/audio behavior. Record actual
decode/staging counts, per-plane payload/stride bytes, uploads, downloads by
purpose, CPU effect calls, queue occupancy and fence/consumer retirement for a
future device run. The display download count must remain zero; validation and
CPU-consumer readbacks are separate. No count establishes timing or benefit.
