# Private SDL GPU shaders

`portable.json` maps all twelve stages for Vulkan/SPIR-V, Direct3D12/DXIL
and Metal/MSL, with entry points, resource counts, per-format bindings,
uniform sizes, vertex inputs and artifact digests. The SPIR-V manifest locks
its reviewed bytes. Only Vulkan is enabled by the production build. DXIL is
compiled offline; MSL is source accepted by SDL's runtime Metal compiler,
and has not been compiled on an Apple host. Neither artifact proves a native
device draw or installed application support. Explicit `--gpu=metal` and
`--gpu=direct3d12` fail before playback until those paths are qualified.

`operations.json` binds the private operation version and IDs to their
existing shader modes, reflected native layouts, constants and independent
fixture hashes. Keep the SPIR-V, DXIL and MSL locks current when changing a
native shader. Update the operation contract and its fixtures together when a
versioned operation changes. Verify the cross-target metadata with
`node tools/gpu/shader-operations.mjs`.

The web packager embeds reviewed GLSL ES 3.00 checker stages into
`shader-operations.mjs`. Its offscreen fixture uses a top-left logical origin
and straight RGBA8UI bytes, including hidden colour. Source hashes, uniform
layout and high-precision integer and float requirements are explicit. Run the
checker fixture on the built website with `FREEJ_BROWSER_SHADER_CONTRACT=1`
and the existing `website/live/tests/browser.mjs` harness.

Verify without any shader compiler:

```sh
python3 tools/gpu/portable_shaders.py
```

For offline regeneration use the exact tools in
`tools/gpu/portable-toolchain.json` (private extraction is sufficient):

```sh
python3 tools/gpu/shaders.py --regenerate --compiler /path/glslang --validator /path/spirv-val
python3 tools/gpu/portable_shaders.py --regenerate --spirv-cross /path/spirv-cross --dxc /path/dxc
```

Regenerate both after source changes. Native generation checks compiler and
library bytes, reflects uniform sizes and binding sets, and compiles every
HLSL stage with DXC validation enabled. SPIRV-Cross emits GLSL's unsigned
multiply intrinsic unchanged in editor HLSL; the reviewed 16-bit limb helper
provides its exact high/low result using 32-bit arithmetic. The CTest
`gpu-platforms-multiply` compiles this actual helper body against a uint64
host oracle. No shader int64 feature is added.

Coordinates retain SDL's upper-left fragment origin and zero-to-one depth;
quad inputs use TEXCOORD0/1 in HLSL and attribute0/1 in MSL. Uniforms consist
solely of aligned vec4 slots, with no matrices or transpose flags. DXIL PSV0
bindings are checked independently of declared HLSL: optimization removes
unused sampler states for texelFetch paths. MSL uses buffer0 and consecutive
texture/sampler indices. `gpu-platforms-formats` rejects missing or duplicate
stages, altered layouts, wrong stages, substituted artifacts, incorrect
semantics and unqualified runtime selection. Driver pixel fixtures remain
necessary before enabling either native backend.

These are build inputs, not an installed SDK interface. All entry points are
`main`, GLSL 450 compiled to SPIR-V 1.0 for Vulkan 1.0. SDL 3.4.20
`SDL_GPUShaderCreateInfo` receives embedded bytes, byte count, `main`, SPIR-V
format, vertex/fragment stage and the resource counts below. Storage texture
and storage buffer counts and `props` are zero. No compiler or shader files
are needed by an installed executable.

| Shader | Vertex inputs / fragment output | Resources | SDL counts |
| --- | --- | --- | --- |
| quad.vert | location 0 position vec2, location 1 UV vec2; UV output at 0 | set 1 binding 0 Transform | 0 samplers, 1 uniform buffer |
| texture.frag | UV input at 0; RGBA output at 0 | set 2 binding 0 combined sampler2D, set 3 binding 0 Modulation | 1 sampler, 1 uniform buffer |
| solid.frag | RGBA output at 0 | set 3 binding 0 Solid | 0 samplers, 1 uniform buffer |
| placement.frag | UV input at 0 (unused); RGBA output at 0 | set 2 bindings 0 source and 1 previous sampler2D, set 3 binding 0 Placement | 2 samplers, 1 uniform buffer |
| placement.vert | procedural six-vertex quad, no vertex buffers; UV output at 0 | set 1 binding 0 Transform | 0 samplers, 1 uniform buffer |
| present.frag | RGBA output at 0 | set 2 binding 0 canvas sampler2D, set 3 binding 0 Scale | 1 sampler, 1 uniform buffer |
| transition.frag | RGBA output at 0 | set 2 bindings 0 A, 1 B, 2 matte sampler2D; set 3 binding 0 Transition | 3 samplers, 1 uniform buffer |
| color.frag | RGBA output at 0 | set 2 binding 0 source sampler2D; set 3 binding 0 Color | 1 sampler, 1 uniform buffer |
| generate.frag | RGBA output at 0 | set 3 binding 0 Generate | 0 samplers, 1 uniform buffer |
| blur.frag | RGBA output at 0 | set 2 bindings 0 source and 1 halo sampler2D; set 3 binding 0 Blur | 2 samplers, 1 uniform buffer |
| fusion.frag | RGBA output at 0 | set 2 binding 0 source sampler2D; set 3 binding 0 Fusion | 1 sampler, 1 uniform buffer |
| editor.frag | RGBA output at 0 | set 2 bindings 0 source, 1 previous and 2 coordinate-map sampler2D; set 3 binding 0 Editor | 3 samplers, 1 uniform buffer |

The spatial fragment's modes 5 and 6 implement the exact invert and Sobel
operations. Invert XORs the RGB bytes with 255. Sobel copies the border and
computes the saturated sum of absolute horizontal and vertical gradients
independently in each RGB byte. Both preserve alpha and use straight RGB
including under zero alpha. They use the existing 64-byte Blur block and
one draw per operation.

SVG raster placement uses the existing 80-byte Placement block. Mode 3 reads
destination width and height from the first two inverse fields, and source
extent from the last two base fields. Its flags encode clockwise quarter turns
in bits 0–1 and source-axis flips in bits 2–3. The host sets scissor bounds
before drawing. The fragment samples at exact integer pixel centers and
performs straight-alpha source-over using the previous target as an input.

Editor reuses placement.vert and a 32-byte std140 block. The first uvec4 holds
the low and high words of the gain numerator and denominator. The second holds
flags to exchange axes, normalize hidden RGB and fade the completed picture,
followed by a reserved zero. Raw source passes leave normalization disabled.
The picture fade runs after all layers and titles. It uses the same integer
rounding as the CPU picture fade, scales RGB and preserves alpha.
Coordinate-map row 0 encodes the x-dependent source axis,
row 1 the y-dependent axis, as low byte R/high byte G/validity B. Invalid rows
leave previous bytes intact. Host-resolved separable maps preserve the CPU's
nearest sampling ties without requiring shader float64. Source RGB is decoded
RGB24 uploaded at its original dimensions, with opaque source alpha.

Straight-alpha blending uses three uint limbs, retaining the CPU's positive
intermediates for any nonnegative int64 rational numerator/denominator. Explicit
carry, multiplication, half rounding and eight-step bounded quotient selection
reproduce the reference __int128 operation without an int64 shader feature.
The no-destination-alpha branch preserves source RGB when the rounded alpha is
zero. Each full-coverage pass reads the previous image and writes its distinct
target/scratch partner; parity chooses the initial clear image so the last pass
lands in the retained target. There is no fixed-function alpha blend.

Fusion uses a 272-byte std140 block: ivec4(count,zero,zero,zero) followed by
eight 32-byte color-operation records, identical to Color's mode/amount/key
layout. Count is 1–8 after host preflight. Each loop iteration retains integer
rounding and channel clamping, then feeds those bytes to the next operation.
Alpha-dependent keying is admitted only as a single operation. Unfused mode
pushes count 1 for every actual draw and alternates target/scratch with parity
chosen to finish in the final target. Both paths reuse placement.vert.

Generate uses a 16-byte uvec4 (phase, seed, zero, zero). Blur uses a 64-byte
std140 block: ivec4(axis=0 horizontal/1 vertical,radius,width,height), followed by
three ivec4s of weights (center, distances 1..8, three reserved zeros). Separate
fragment pipelines avoid binding an uninitialized sampled texture during source
generation. Both reuse placement.vert. Integer texelFetch and explicit clamping
implement the finite kernel/byte quantization described in ../README.md.
Mode 2 uses the same block for convolution. It stores nine row-major Q8
weights and the Q8 bias in the weight slots, followed by two reserved zeros.
The source and output are distinct and no intermediate texture is needed.
Mode 3 extracts the glow mask with threshold and spread in the first two
parameter slots. Mode 4 uses gain and RGB tint in the first ivec4, reads
the processed halo on the second sampler, and composites the original over
it. The other modes bind their input on both samplers. The glow mask and
Gaussian axes alternate distinct targets before the final composite.
Spatial solid generation uses the existing Solid block with a straight RGBA
vec4 normalized from the supplied bytes. Both source programs bind no
textures. Browser generation writes straight BGRA bytes to the integer
compositor target and hands the texture directly to subsequent passes.

Color reuses placement.vert and a std140 32-byte pair of ivec4s at offsets
0 and 16. The first is kind (brightness 0, contrast 1, saturation 2, key 3), quantized
amount, threshold and softness; the second is key RGB and reserved zero.
Integer code-value math, inclusive key threshold and alpha rules are specified
in ../README.md. Host preflight bounds every intermediate to signed 32-bit.

Transition uses the existing procedural placement vertex shader and one
16-byte ivec4 containing kind (crossfade0, left/right/up/down wipes1–4, luma5),
Q16 progress0–65536 and canvas width/height. Every pixel is sampled by integer
texelFetch. The third sampler binds A when no matte is needed, so every declared
binding is valid. Its straight RGBA integer formulas and endpoint overrides
match the independent scalar implementation described in ../README.md.

The browser compositor uses an integer RGBA8UI target carrying straight BGRA
bytes at the same logical coordinates. Its transition program binds the
first and second inputs to units 0 and 1, and the matte (or first input for
two-layer modes) to unit 2. The `modeProgressExtent` uniform carries the same
mode, Q16 progress and extent. It reads luma in RGB order and hands straight
BGRA bytes to the next pass. It shares the portable CPU pixel rule and native
odd-size fixture vectors.

Presentation uses the procedural placement vertex shader and a 32-byte pair of
ivec4 uniforms. Its first two values are floor(source extent × 65536 / acquired
drawable extent). It samples with texelFetch at (step/2 + pixel × step) >> 16,
matching the pinned SDL nearest surface scale, including truncated steps at
odd ratios. The pipeline uses the actual swapchain format with blending
disabled. The logical target remains straight RGBA; alpha is not applied twice.
The live mode has zero in the remaining six integers. Review sets the third
integer to one and supplies the truncated destination x/y/width/height in the
second vector. It reproduces SDL's seven-bit bilinear scaler with vertical
then horizontal integer truncation. Controls use a separate transparent texture
and a lazy straight-alpha overlay pipeline; unchanged UI rows are not uploaded.

Vertex input stride is 16 bytes: position at offset 0, UV at offset 8, both
`SDL_GPU_VERTEXELEMENTFORMAT_FLOAT2`. The quad shader transforms input position
by `position * scale_offset.xy + scale_offset.zw`; z=0, w=1. It accepts a
six-vertex triangle-list quad. The three seed uniform blocks are std140 with one vec4 at
offset 0, 16-byte alignment and 16-byte size. Transform holds scale x/y then
offset x/y. Modulation and Solid hold RGBA floats. Texture output multiplies
sampled straight RGBA by modulation; Solid writes the provided color. Values
target an `SDL_GPU_TEXTUREFORMAT_R8G8B8A8_UNORM` render target. Texture filtering
and blending are pipeline/sampler state, not baked into shaders. These seeds
are not a claim of pixel parity or a rendered frame.

Placement uses a separate std140 80-byte block of five ivec4s at offsets
0, 16, 32, 48 and 64. The first contains destination x/y, sampling mode (identity=0,
zoom=1, rotation=2), and horizontal/vertical flip bits. The second contains
the signed 16.16 inverse matrix in row order. The third contains the signed
16.16 base x/y and original source width/height. Integer fragment coordinates
subtract the destination origin before applying that matrix. `texelFetch`
preserves nearest-neighbour bytes independently of normalized sampler rounding.
Out-of-source rotated texels write RGB zero, alpha 255, matching live SDL copy
which wraps both the transformed raster and original pixels without alpha.
The fourth holds operation (copy=0, constant alpha=1, source alpha=2), constant
alpha, final layer opacity and the qualified SDL arithmetic profile. The fifth
holds clipped left/width (other components reserved). The previous image is a
distinct completed pass target. Integer byte arithmetic reproduces SDL blending
and then fades every resulting channel with `(after*opacity + before*(255-opacity)
+ 127)/255`. Copy bypasses the previous image when fully opaque. Constant alpha
uses the qualified scalar 128 averaging or the SDL SSE2 byte-only blue tail;
source alpha always uses combined floor division by 255. No fixed-function
blending, sRGB conversion or premultiplication is enabled. The host bounds every
fixed-point intermediate before submission; filtered sampling stays on CPU.

Linear operation IDs 3/4/6/7/8 select saturated add (also the production MEAN
alias), saturated source-minus-destination, absolute difference, saturated
unnormalized product, and REDMASK. ID 5 remains unused. These operate on RGBA
bytes, including alpha. REDMASK ORs only source red into destination red, then
maps each destination channel to 255 when it is at least the threshold in the
constant-alpha slot, or zero otherwise. The existing final opacity follows.
The host verifies registered callback identity and native arithmetic before
admission; no shader asset/resource count or installed tool dependency changes.

SDL's SPIR-V convention reserves set 0 for vertex sampled/storage resources,
set 1 for vertex uniforms, set 2 for fragment sampled/storage resources and
set 3 for fragment uniforms. Binding indices in each used set start at zero.
The contract was checked against pinned SDL 3.4.20 SDL_gpu.h and
[SDL_CreateGPUShader](https://wiki.libsdl.org/SDL3/SDL_CreateGPUShader).

Regenerate offline from the repository root:

```sh
python3 tools/gpu/shaders.py --regenerate \
  --compiler /path/to/glslangValidator --validator /path/to/spirv-val
python3 tools/gpu/shaders.py
```

The compiler must report exactly `Glslang Version: 11:15.2.0`; validation uses
SPIRV-Tools v2025.1 and `--target-env vulkan1.0`. Fixed compiler arguments are
tracked in manifest.json. The reference Linux amd64 tools come from signed
Debian trixie packages `glslang-tools=15.1.0+1.4.309.0-1` (the executable reports
15.2.0) and `spirv-tools=2025.1~rc1-1`. Tool and package identities are recorded
in tools/gpu/toolchain.json. Versions are checked before regeneration; the
generated manifest and paired-build test establish exact output identity.
Other tool builds require matching regenerated hashes rather than presumed
equivalence. The generated artifacts do not contain temporary absolute paths.

glslang uses BSD-3-Clause with MIT and parser/debian component notices;
SPIRV-Tools uses Apache-2.0. Complete recorded package license notices are in
tools/gpu/licenses. Compilers, validators and their support files are development
tools only and are excluded from installation rules.

CMake checks source/artifact SHA256, SPIR-V header/instruction bounds and
entry-point stage before embedding. Every source, binary and manifest is a
tracked custom-command dependency. Build logs print source/artifact hashes.
Source changes require explicit regeneration; stale artifacts stop a build.
ELF builds mark arrays `used,retain` when supported, retaining private bytes
under section garbage collection without exporting symbols. Linked tests check
the private registry, stage and alignment; release gates inspect staged library
bytes directly. Strict-static and portable graphs omit the target entirely.

## RGB to NV12 for H.264

The private Vulkan compute shader `../rgb_to_nv12.comp` takes the composed
RGBA8 UNORM canvas as full-range BT.709 RGB. It samples texels at integer
coordinates and ignores alpha, as the H.264 CPU converter does. Luma uses
BT.709 with offset 16 and scale 219. Chroma uses the BT.709 colour differences
with offset 128 and scale 224. It averages each horizontal pair and filters
vertically around the midpoint of each row pair. The eight weights are
`[-9, -27, 77, 279, 279, 77, -27, -9] / 640`, with edge pixels extended.
This is the centered bicubic filter (B = 0, C = 0.6) at the 2:1 reduction
used by the L6 RGB conversion. The shader uses Q12 matrix coefficients, rounds
to the nearest byte with half values rounded up and saturates to 0–255.
The tests allow one code value of difference from the independent BT.709
calculation and L6's swscale output. Black luma 16, white luma 235 and neutral
chroma 128 are exact.

Each four-pixel by two-row block produces two packed luma words and one
packed chroma word. The chroma plane stores Cb first, then Cr. Both planes use
the image width in active bytes, rounded up to a multiple of four for the
stride. Extra row bytes are zero. The first luma row starts at byte zero, and
the first chroma row starts at stride × height. A single storage buffer copy
uses this layout on little-endian hosts. SDL checks the sampled colour target
format before pipeline creation. The supported geometry has positive, even
dimensions up to 8192, with a minimum height of 12. Shorter images use the
CPU conversion because its bicubic filter uses fewer taps at those heights.

The GPL-3.0-or-later source and SPIR-V use a separate lock and the existing
glslang and SPIRV-Tools pins and notices in `tools/gpu`. Regenerate with
`python3 tools/gpu/nv12_shader.py --encode --regenerate --compiler /path/glslang --validator /path/spirv-val`.
Run the same script with only `--encode` to verify the source, artifact and
embedded bytes without those tools.

Live placement mode 4 samples a fitted crop using 16.16 pixel centers,
seven fractional bits and one final truncation. The inverse diagonal holds
the steps, and base/size holds the source crop. Admission checks SDL's
linear sampling profile. Compositing and opacity follow interpolation.
