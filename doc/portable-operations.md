# Portable picture operation values

`src/engine/portable_operations.h` defines the private C++20 operation contract
used by the native Picture adapter, the native scalar/GPU plans, and the WASI
reactor. Contract version 1 uses the explicit `Operation` IDs in that header.
Existing Picture `native:…` identifiers and shader mode ordinals keep their
current meanings. The WASI `over` operation has no native Picture identifier.
Pass numeric IDs and bounded values across a bridge. The C++ structs and
metadata strings are implementation details.

The registry records input count, extent, border, clock, seed interpretation,
quantization and alpha rules. A checker source takes its extent explicitly and
uses the seed bytes for X and Y offsets, checker parity and alpha, starting at
the least significant byte. Its phase is whole milliseconds modulo 256.
Its native sample clock truncates binary64 seconds to signed nanoseconds.
`native:solid` takes an explicit extent and straight `0xRRGGBBAA`, including
RGB at zero alpha. It uses no phase. These zero-input operations have a
resident path in both the SDL Vulkan and WebGL 2 backends.
Transition progress is the floor of elapsed time divided by duration in Q16,
clamped to the endpoints. Gaussian blur rounds Q14 channel sums after each
axis, with clamped coordinates and independent straight colour and alpha.
WASI `over` rounds the product of source alpha and double opacity before
applying straight source-over. Native SDL blend modes and editor composition
retain their own rounding rules.

Portable kernels are pure at their specified inputs, clock and seed. Observing
an output stops fusion across that point. A plugin name is ineligible as a
portable operation alias. The caller retains leases, plugin state, callbacks,
and device resources. Check version, operation, arity and controls before any
resource allocation or plugin invocation.

## Pixel representations

| Representation | Components | Pitch and origin |
|---|---|---|
| Native word | Numeric `0xAARRGGBB` on any host | Logical top row first, four bytes per word |
| WASI word storage | Bytes `B, G, R, A` because WASI stores native words in little-endian order | Packed rows, `width * 4` bytes per row |
| WASI outward `pack_rgba` | Bytes `R, G, B, A`, including hidden RGB | Packed rows, `width * 4` bytes per row, top row first |
| SDL texture upload | Explicit RGBA, BGRA or ARGB bytes, or numeric native words | Declared byte stride and offset to the logical top row within the payload. A negative stride addresses lower offsets. The upload packs to RGBA in logical row order. |

`FrameFormat::rgba32` is a historical native frame tag. Uploads also require
an explicit `PixelEncoding` so numeric words and RGBA bytes take their own
conversion path. Padded rows and bottom-up storage use the supplied pitch and
first-row offset. Pixel count, packed byte count and accessible row bounds
are checked separately.

## Graph analysis

`src/engine/portable_graph.h` consumes ordered positions and immutable node
values. Each edge must reference an earlier node in the graph being planned.
Resolving external handles to positions remains the adapter's responsibility.
The analysis keeps repeated edges for invocation and liveness but counts one
upload or materialization per producer and transfer direction. The public
output and any explicitly observed intermediate remain live through the last
step. A CPU consumer marks a GPU input for materialization at that boundary.

CPU nodes split GPU components. If any native operation in a component is
unsupported by the selected backend, the whole component uses the CPU. Native
admission retains the existing two-operation threshold, with a single GPU node
eligible when directly presented. The planner reports targets, scratch,
observation buffers, distinct uploads and retained history in logical bytes.
Backends can supply hard node, upload and byte limits. The native resource
pool also checks live slots, retained history, cached textures and allocation
failures before submitting the graph. CPU fallback happens before evaluation
when admission fails.
