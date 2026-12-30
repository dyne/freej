# Audited still effects

`Freior::audited_still_effect()` identifies an audited effect implementation.
It does not establish that a source is immutable or authorize caching by itself.
The Linux image producer separately admits private stills for bounded reuse.

The initial audit covers `sobel` and `invert0r` from frei0r revision
`72dabf9034afa956cd7403cc8aca3bb9fcab7e11`, built as the all-profile,
Cairo-enabled x86_64 musl bundle. Its producer provenance records source archive
SHA-256 `e7f826476784d0d8f64d6f55bfc3fec6583f7a2f868db5beda0e1f6b616e6b00`.
The reviewed static archive has SHA-256
`c4f562d09f9fce1877981eeb52820b02ec47d306615b79af8d9055ed8bce82f3`.
CMake hashes the actual linked archive and refreshes the generated inventory
when it changes. The audit requires this exact digest and the canonical pointer
returned by the linked bundle registry for the effect ID. A copied descriptor,
arbitrary registration, display-name alias, DLL or directory module is excluded.
Another compiler, platform or archive needs a separate audit; matching producer
metadata or a source revision alone does not admit it. Current Windows archives
are excluded by this audit.

The inspected source files have these SHA-256 digests:

| Source | SHA-256 |
|---|---|
| `src/filter/sobel/sobel.cpp` | `20ce66e8617c94c479979277091dcfffb6cf6493792e6c568a35081e54b17ac3` |
| `src/filter/invert0r/invert0r.c` | `73b3de996a6b3e897c763550a376bf9f0bf26f1b035aee8106b2ca07d8b0756d` |

Both store dimensions per instance, have no parameters, ignore the time
argument and retain no frame history. Sobel computes clamped `abs(Gx)+abs(Gy)`
independently in each RGB byte lane, copies alpha and copies the first/last rows
and columns unchanged. Invert0r replaces each RGB byte with `255-channel` and
copies alpha. Both process hidden RGB when alpha is zero. Image analysis uses
different semantics and cannot replace either plugin.

## Provider eligibility for live effects

The WASI bundle is built from locked frei0r revision
`8bd7873af265493b69b39f5274851bfca59ebefd`. Both files in the source table
have the same hashes as in the pinned native bundle. The ABI headers, Sobel
support headers, descriptor template and registry template also match.
The reactor links the WASI SDK's debug-stripped archive with SHA-256
`97f67bb8f05f923f09bcf29c5409f22c96c71b5d9f9128c913530d08e46cc05c`.
Stripping removes build paths from debug data. CMake hashes the archive it
actually links and checks the two plugin source files in the smoke build.
If stripping is unavailable, the original archive links and uses its own
digest for admission.

| Registry ID | Plugin version | Type and byte layout | Per-instance state |
|---|---|---|---|
| `invert0r` | 0.9 | Filter, RGBA8888, no controls | Width and height only |
| `sobel` | 0.2 | Filter, RGBA8888, no controls | Width and height only |

Both providers ignore timestamps and use their ordinary construction and
destruction callbacks. The audit checks the selected canonical descriptor
pointer, descriptor version, callback shape, frei0r ABI, plugin version, color
model and parameter count. Frame admission still uses the host's limits.
The native frei0r boundary accepts dimensions divisible by eight from 8 to
2048. The WASI reactor further limits each extent to 1024. The plugin
boundary uses contiguous 32-bit pixels. The WASI host swaps red and blue
between its internal words and the plugin's RGBA bytes.

The reactor's host-only `freej_effect_audit` export reports the two rows.
`unverified-source` and `unverified-archive` identify build exclusions.
`missing-provider`, `unverified-provider` and `provider-contract` identify
registry or metadata exclusions. A directory module or DLL is unaudited,
including modules advertising the same name or version. An `eligible`
provider still needs an eligible frame and renderer.

The browser records eligible calls into its WebGL frame graph after the
original slot setup and control validation. Each filter uses one integer
texture pass. A CPU consumer can materialize the operation from the same
evaluated graph. A failed submission reuses that graph for recovery, including
the results of any CPU plugins already called during evaluation. CPU scene
rendering and unaudited providers retain the original plugin updates. Host
embeddings can set `substituteAuditedEffects: false` on `createSceneRuntime`
to keep those calls during graph recording as well.

Native Picture graphs can select the same replacement for a canonical
provider in the audited bundle. The native graph preflights its normal budget
and observes the original construction and reset boundary. Unsuitable or
CPU-only graphs execute the original placement once. A failed submission
preserves the graph's existing failure and publication behavior. The existing
CPU renderer and effects-disabled build keep the original plugin calls. The
software-Vulkan directory-provider build uses the original modules and can
exercise the explicit operations. The audited strict-static profile has no
Vulkan backend.
Linux ImageLayer keeps its audited CPU still cache.

Use `frame.invert(input)` or `frame.sobel(input)` to request the portable
operation explicitly in the browser. Native shows use
`Picture.native("native:invert", [input], {})` and
`Picture.native("native:sobel", [input], {})`. The shipped scenes
`audited-filters.js` and `gpu-audited-effects.js` exercise both modes.

`frei0r-still-audit` checks independent scalar pixel oracles on constant, ramp,
checker, hidden RGB and mixed-alpha inputs at three times. It exercises padded,
unaligned caller rasters, minimum extents and each maximum extent. It checks
copied borders and alpha, input ownership, corrupted-channel controls, unknown
archive digests, copied descriptors, identical display names, repeated context
creation/refresh and retained instances after context teardown. A zero-parameter
temporal fixture counts calls and changes output. Reordered, inactive and
reactivated chains and zero-opacity composition remain observable.

Those pixel oracles and required effect IDs apply only to the exact audited
archive. Other bundles, including the minimal native CI bundle without a plugin
catalog, run an exclusion check over every available registration and synthetic
temporal/name-collision controls. They need no Sobel, delay0r or audited pixel
semantics. The audited run also exercises this fallback verifier with a
restricted inventory containing only synthetic providers. An empty inventory
and an injected eligible registration must fail that verifier. This local
inventory control does not claim to execute the alternate SDK binary.

The canonical `FilterChain` packs caller rows and `Freior::dispatch` owns aligned
private ABI buffers and canonical BGRA conversion. Windows `ShowHost::State::render`
calls this chain before placement and opacity. `MixControls::draw` uses the same
ordering and is exercised directly in the portable test. Linux `Layer::do_filters`
uses the legacy `process`/`process_at` byte-lane contract; separate tests compare
both audited effects there without changing it. The portable tests do not prove
native Windows DLL loading or display behavior.

Run the registered checks in an existing matching bundle build:

```sh
cmake --build build --target frei0r-still-audit frei0r-host-test mixer-reference-driver
ctest --test-dir build --no-tests=error --output-on-failure \
  -R '^(frei0r-still-audit|frei0r-host-test|frei0r-mixers|frei0r-controls|mixer-reference)$'
```

The exact native `ImageLayer` keeps its converted source private during producer
sampling. Calling its public native `feed()` exposes writable pixels and revokes
reuse for that source generation before returning the pointer. A successful
replacement creates a new private generation. Subclasses, drawing, video,
arbitrary chains, inactive filters, nonzero parameter state and unverified
providers retain ordinary execution. Windows archives remain unaudited and the
Windows filter path is unchanged.

One active audited filter can retain one private owned result per image. The
process-wide LRU limits result pixel payloads to 64 MiB. Keys include source
revision/address, dimensions, pitch, source/publication formats, filter instance
and prototype, construction/reset/error revision, ABI buffers, chain size,
enabled state and the required zero parameter count. Replacement, detach, close,
ineligible state and errors invalidate the result. Allocation or budget refusal
uses the ordinary path. Existing aligned plugin buffers remain private.

Source/cache state lives behind the existing frame-store pointer and per-instance
epochs live in the opaque module, preserving public C++ object layouts and the
plugin ABI. Construction, reset and errors retire only the affected instance.
Teardown erases its record; address reuse receives a fresh epoch. Missing
tracking allocation or epoch exhaustion disables reuse. Peer changes across
contexts leave an unchanged eligible still cached.

Cached pixels are never returned by `feed()` or `do_filters()`. Each producer
publication copies them into the ordinary owned frame generation; placement and
opacity act later. This retains publication lifetime and protects cached pixels
from native aliases to published frames. It does not remove publication copies,
composition, presentation or uploads.

`frei0r-still-cache` exercises actual indexed Linux dispatch for both effects,
pixel oracles, mutable-source revocation, source/instance replacement, reset,
detach, resize, errors, allocation refusal, LRU pressure, mixed chains and
temporal zero-opacity controls. Independent mechanism controls vary every key
field and retain frame leases across eviction. Filter diagnostic scopes represent
actual dispatch: cache hits do not add filter scopes. Pack scopes count the
private plugin input copy and the cache result copy when they occur; the schema
still has no general cache-event counter. No operation count establishes speed.
