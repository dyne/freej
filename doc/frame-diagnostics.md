# Frame accounting contract

The Linux and Windows JS show hosts provide optional buffered JSONL diagnostics
through `src/engine/frame_diagnostics.h` and `frame_ledger.h`. They preserve
scheduling, event processing, media clocks, audio ownership and pixels.
The synthetic CTests use injected integer nanoseconds; they establish accounting
correctness, not host performance or native Windows readiness.

A sample covers the actual previous synchronous `run` return to the next
actual `run` return. A scheduled deadline, queue insertion, worker start and
presentation completion are distinct events. Sample zero starts at observation
initialization and includes first setup through the first return. `finish()`
seals a terminal post-return tail on normal exit, interruption or error. This
tail is not an extra rendered frame. IDs increase even when bounded sample
storage overflows. Finishing is idempotent. Positive-duration runs can contain
multiple rendered frames in one return interval; those need separate span or
output indices when interpreting diagnostics. Hosts advancing an
`on_show_frame` callback use the completed native tick as the boundary because
there is no synchronous JS `run` call in that mode.
The script caller stamps the boundary after its synchronous native call and
future have completed. Stamping it on the event worker before waking the
caller would omit completion-to-return time and violates this contract.

The host owns the ledger until all worker scopes have ended. It assigns stable
lane numbers and explicitly passes a parent token to a receiving thread.
Nested scopes on a lane must also pass their parent. A synchronous queue wait
contains its worker operation as a causal child: enqueue-to-start and
completion-to-return remain queue wait; worker time replaces that blocked
portion in exclusive wall totals. The ledger mutex protects capture records
only and must never enclose host work. Caller/worker ordering must already be
provided by the existing queue or future. It supplies no work synchronization.
Nested synchronous requests preserve their parent in both directions. The
top-level script-evaluation request is excluded because it spans many returns.

Every inclusive span retains its timestamps, ID, parent, frame and lane.
Exclusive totals partition each interval once, selecting its deepest causal
child. Inclusive totals may overlap and must never be added to wall totals.
Unrelated simultaneous branches have no unique wall owner: their overlap is
`unobserved` and the sample is incomplete. Missing ends, invalid parents,
cross-return spans, a backwards clock or exhausting the 256 simultaneous
scope slots make the affected sample unobserved. Stage totals and counters
accumulate at event boundaries independently of retained detail. A frame
with `detail_complete: false` can still have complete timing. Use the frame
totals directly when individual spans are missing. Dropped samples are counted separately. The implementation
does not infer work from a blocked thread or treat a missing worker as zero.
An unfinished span affects every subsequent sample through its observed end or
the terminal boundary. Logical frame ownership and event order distinguish an
end before a return from one after it even when the clock values are equal.
Inclusive extents are clipped to each sample; an open span contributes only
its observed partial extent through that sample's boundary. A late end cannot
revise a previously closed sample. Counts belong only to the origin sample and
are accepted only while both their span and origin interval are active.
After `finish()`, end/count requests are harmless no-ops, allowing outstanding
RAII scopes to clean up without mutating sealed observations or reading clocks.

Uninstrumented first-sample time is `setup`; subsequent residual time is
`js_residual`. These are inclusive residual categories, not a pure JS engine
measurement. Explicit `unobserved` scopes can identify known coverage gaps.
Allocations, calls, bytes and misses count explicitly observed operations.
An observed zero differs from unknown. Saturation is flagged. The scope of
each counter follows the span stage and the specific instrumented call.

The category vocabulary separates native callbacks, queue wait/work, raster,
gradients, conversion, packing, filters, scale, blend, writer, present and
intentional wait. CPU submission, completion, synchronization and transfer are
distinct categories. No CPU span establishes GPU execution or GPU memory use.
Those observations remain unavailable until an actual provider supplies them.
Gradients rasterized inside a Cairo fill cannot be split from raster time by
merely timing gradient construction: the host must label such costs inclusive
or unknown rather than inventing a separate execution cost.

Instrumentation entry points include Windows `ShowHost::execute`,
`State::invoke`, `ShowHost::run` and `State::render` in
`src/windows/playback.cpp`; `draw` in `src/windows/drawing_js.cpp`; Linux
`Context::cafudda` and the script-owner handoffs in `src/context.cpp` and
`src/script_thread.cpp`; `FilterChain::process` in
`src/engine/filter_chain.cpp`; `Renderer::render` in `src/mixer.cpp`; and the
existing opt-in `CpuReplay` counters in `src/gpu/cpu_replay.h`. Windows drawing
copies, atomic publication and straight-alpha conversion are separate from
the callback. Linux indexed export, positive runs and worker frames have
different ownership and must keep their existing sample clock.

Capture storage is allocated once, only when a ledger is explicitly created.
A null-ledger `Scope` reads no clock, allocates no storage, acquires no lock and
binds no thread state. Summarization allocates only for the enabled consumer
after capture; it is not intended for per-call logging. Host wiring must retain
the disabled fast path and report overflow rather than silently extending
storage. The process observer is null by default. Disabled phases perform a
null check and use no clocks, allocations, locks or output. The CLI has no normal
environment selector. An explicitly enabled capture uses one bounded ledger;
workers finish before it is serialized and destroyed.

## CLI and records

Put `--frame-stats=NEW_FILE` before the command or live options. The optional
`--frame-stats-limit=N` bounds both span and sample storage to 1..100000 each;
the default is 8192 each. Both selectors require `=` and reject duplicates.
The file is created exclusively; existing files, standard output (`-`), and
aliases of selected show inputs/outputs are rejected. Normal stdout remains
available for the existing CLI result. For example:

```sh
freej --frame-stats=trace.jsonl edit render --show show.js --size 1920 1200 --fps 30 --duration 10 -o show.mkv
python3 tests/frame-diagnostics.py trace.jsonl
```

Collision checks make paths absolute before canonicalization, including dot
and parent components. The Unix live check uses the host's getopt grammar:
separate, attached and clustered `-j`, positional `.js`/`.freej`, and
`--record-vaapi FILE` or `--record-vaapi=FILE` retain their existing meaning.
Other option values and `--` retain their parser ownership. Windows ordinary relative, drive-absolute and UNC paths
use ordinal case-insensitive comparison. Extended/device and drive-relative
paths, and components ending in dots or spaces, are explicitly rejected for
diagnostic collision checks. Native Windows verification remains required.

The header and final summary use schema version 1. Frame records contain IDs,
interval boundaries, exclusive/inclusive stage amounts, observed counters and
coverage flags. Span records preserve causal parents, lanes and logical order.
The summary reconciles retained intervals, total observed/dropped samples and
all dropped spans, including those in dropped samples. It preserves the host's
exit status on normal completion, script failure and handled interruption.
Legacy Unix immediate exits also seal the capture and identify help, version
or missing-script termination. The historical zero exit for a missing `-j`
file remains visible as `termination: "missing-script"`; status alone does not
establish that a show ran successfully.
Buffered write/flush/close failures produce a nonzero process result. A forced
kill or process crash may leave an empty or incomplete file: absence of the
final summary is never success.
The parser checks required classifications, retained/dropped frame bounds,
parent and event ordering, counters and inclusive extents. For complete samples
it independently derives the exclusive stage partition from causal spans.

For compiled-out and Windows CPU profiles, the summary's `backend_work`
counts zero FreeJ GPU draw passes, uploads, downloads, texture bytes and
renderer fallbacks. The GPU-enabled CLI remains `unverified` and those values
remain null. GPU timing, measured transfer and memory fields are independently
null on these CLI observation routes.

The `pack` spans include logical bytes copied into owned frame storage and
the indexed encoder input preparation. The CPU window `transfer` spans count
the destination blit payload; a `present` call is the successful window
surface update. Indexed video `writer` spans count submission and the
unpadded video input payload. These are software operations, separate from
FreeJ GPU backend work.

Linux export encoding runs asynchronously. Spans belong to their observed
return interval. When the call site knows its indexed input, the span provides
`source_frame` as a separate identity. Timed live recording and other sites
without an index leave that field null. Overlap and crossing coverage remains
visible. Selected allocation counters describe capacity growth, and deadline
misses remain unknown.

Local correctness checks use injected clocks, including a BUILD_TESTING-only
`FREEJ_TEST_STATS_CLOCK=step` hook for the real CLI. It changes diagnostic
timestamps only. Production builds omit that CLI hook. These checks do not
measure host performance or qualify a GPU. Native Windows and physical display
validation remain separate future runs requiring authorization.
CTest passes configured Cairo, provider, renderer and platform inputs to the
fixtures. Cairo-off uses GeometryLayer, DIRECTORY uses the existing brightness
fixture when supplied, and GPU-capable CLI builds expect `unverified` rather
than assuming CPU fallback. The Linux interruption fixture observes the
installed SIGINT handler before sending one signal; it uses no fixed startup
sleep to infer readiness.

Run the registered synthetic cases with:

```sh
cmake --build build --target freej frame-ledger-driver frame-diagnostics-driver
ctest --test-dir build -R '^frame-(ledger|diagnostics)-' --no-tests=error --output-on-failure
```

### Live Windows composition

A frame may have a CPU `compositor` and Vulkan `presenter`. The latter can
display an uploaded CPU canvas. `fallback` names the rejection and, for
placement failures, `layer_index` indexes the sampled draw list from zero.
`source_size` and `placement_size` are pixel pairs before fitting.
`cpu_filter_calls` counts active one-input CPU filters and native CPU effects.
`gpu_effect_passes` counts submitted spatial passes within `draw_passes`,
including any submitted before a later fallback. The host `cpu_submit`
stage includes effect preparation and submission.
The live history path reports upload bytes, calls, cache hits and draw passes.
Summary backend counts cover retained live observations only.
`host_record_submit_ns` overlaps the CPU submit stage. Device execution
and memory remain unknown. No GPU wait is inserted to measure them.
