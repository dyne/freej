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
