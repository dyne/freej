# Blender rendering capabilities

| Selection | Renderer | Required inputs | Availability |
| --- | --- | --- | --- |
| `FREEJ_WITH_BLENDER=OFF` | None | None of the 3D libraries | Supported; no Blender factory |
| Compatibility, Blender ON | EGL / threepp OpenGL | Linux EGL >= 1.4 and a usable offscreen context | Supported; host driver decides hardware or software rendering |
| Strict static, Blender ON | Ray reference / SIMD CPU | Bundled CPU sources and matching static SDK | Supported; no EGL or Vulkan loader |
| `RAY_ENABLE_VK_IMPL=ON` | Vulkan Ray | Absent GPU implementation, shaders, SDK and target wiring | Rejected at configure, including with Blender OFF |

The Ray NOTICE pins commit `791c093746ebda1bb2edcf103563c5c4915dc0bb`.
Its 398-file CPU distribution includes 276 generated CPU assembly kernels,
reference and SIMD renderers and Ray's top-level MIT license. This is not a
license statement for every included component: `Ray.cpp` includes
`third-party/renderdoc/renderdoc_app.h` (Baldur Karlsson, MIT); the compiled
`internal/UNetFilter.cpp` unconditionally includes
`internal/precomputed/__oidn_weights_hdr_alb_nrm.inl` (Intel, Apache-2.0),
including when assembly convolution is disabled. Their own source notices
must be considered separately. The FreeJ adapter defaults
`RAY_ENABLE_ASM_CONV=OFF`; optional denoiser kernels are not GPU shaders.
`Config.h.in` enables CPU implementations only. `Ray.cpp` retains conditional
GPU calls, but `internal/RendererVK.h`, `internal/RendererVK.cpp`, GPU shaders,
generated SPIR-V and GPU SDK files are absent. `VulkanFunctions.h` declarations
do not provide a renderer or loader implementation. Enabling a macro cannot
complete this distribution. Strict static retains CPU-only policy.

The threepp playback archive is independently pinned at
`a03dfd57b94ea25e46f4c853dda41755e9c8906c`. Its manifest covers 437 files,
110 source entries and 140 OpenGL shader chunks. Configure checks archive
SHA-256 `165fd3613fdb1ee5adec686d2b3eac5be7ebefb65f817f3355a336bff69975a2`;
`blender-vendor-manifest` checks contents and notices. These OpenGL chunks do
not supply Ray Vulkan shaders. Ray LICENSE/NOTICE and threepp license/notices
are installed with their enabled backends. The existing Ray installation
copies its top-level LICENSE.md and NOTICE only; it does not install the
RenderDoc or Intel source notices separately. This audit records that packaging
boundary and does not establish a complete third-party redistribution review.

A future Vulkan Ray update needs a pinned, complete GPU source manifest,
generated shader/toolchain provenance, SDK dependencies and redistribution
notices for every added component. Rights and required inputs for the absent
components have not been established.
That update also needs a separate opt-in non-strict target, explicit renderer
selection, a documented runtime Vulkan loader contract and tested failure
behavior. SDL GPU's device is not automatically Ray's device. Texture sharing
requires public compatible device, format, synchronization and release
ownership contracts. Without them the boundary remains CPU pixels with backend
readback and composition upload counted separately.

EGL rendering, CPU Ray rendering and SDL GPU composition of existing Blender
frames are separate capabilities. A software EGL context or Vulkan software
ICD does not establish hardware acceleration.

Existing Blender frames enter the ordinary live immutable generation cache.
Paused, unfiltered worker ticks and changes of layer position retain the same
publication and uploaded texture. Active filters still execute on every tick;
removing a filter restores the unfiltered source before reuse. Scene edits,
exact sample requests and target resizing publish a new generation. Closing a
layer retires its source without invalidating leases held by an in-flight frame.
Device loss or resource pressure uses the existing complete CPU fallback.

Backend pixel reads and compositor transfers are independent work. The native
qualification records successful backend reads/bytes, host render-and-pose
time excluding the pixel-read interval, pixel-read time and compositor upload
recording time/calls separately. EGL pixel-read timing can include completion
of earlier GPU work; these are host observations, not GPU execution timestamps.
Ray's pixel-read interval is a CPU copy/conversion, not a GPU transfer. Display
composition needs no further whole-canvas download; explicit validation captures
are counted separately. No public shared texture/device contract is assumed.
