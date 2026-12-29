# Native GPU benchmark method

Hardware performance qualification remains unknown on both x86_64 and ARM64.
Software Vulkan observations do not establish hardware benefit or eligibility.
Keep automatic selection conservative until a class has measured pixel,
recovery, memory and deadline evidence.

The Plan B composition proposal keeps one existing device and bounded resources.
The current 64 MiB payload budget cannot hold three full-size 1920 × 1200 source
generations, their upload buffers and two targets, even before scratch storage.
The proposed initial lane keeps accumulating history and known CPU consumers on
CPU. Direct Vulkan offscreen checks verify two existing shaders. They establish
no SDL composition, native Windows delivery or hardware benefit.

The source checkout contains ownership and recovery details in
`doc/plan-b-composition.md` and shader reproduction and integration limits in
`doc/plan-b-shader-check.md`. These research pages belong with the source
checkout and are not installed with the runtime package.

Build the `gpu-rollout-driver` target in an optimized compatibility build.
`ctest --test-dir BUILD --no-tests=error --output-on-failure -R '^gpu-rollout-compare$'`
runs a short accounting and pixel check. It owns a private Xvfb when available;
an absent adapter skips unless `FREEJ_GPU_TEST_ICD` or `--require-gpu` requires it.
No package installation or driver provisioning occurs. DIRECTORY builds supply
`BUILD/tests/libgpu-rollout-effect.so`; BUNDLE builds supply `builtin`.

On an actual adapter and the operator's display, run exclusively, with no
concurrent build or other benchmark:

```sh
python3 tests/gpu/rollout.py --driver BUILD/tests/gpu-rollout-driver \
  --plugin BUILD/tests/libgpu-rollout-effect.so --output evidence \
  --qualification --native-display --require-gpu \
  --power-state AC-performance --refresh-hz 60 --present-mode observed-default
```

Record the actual power and presentation observations; omit unknown values
instead of assuming the example. Native display mode preserves the caller's
adapter, display and Mesa cache settings. Local software checks use a private
32 MiB Mesa cache, removed afterward. Disabling shader caching caused severe
software timing regressions on the measured host and is unsuitable for a
representative warmed comparison.

Qualification uses 60 warmup and 600 measured frames per run at 1920×1080 and
3840×2160, three repetitions in alternating off/Vulkan/auto order. The source
generator is the L2 CPU reference Tile: one moving synthetic movie, two videos
with logo/caption, eight translucent tiles and no-clear history. Mixed frei0r
and two-output variants extend the same inputs. Single-layer timing uses a
plain untransformed control: the historical L2 rotating single is a separate
capability probe. The 4K rotation probe exceeds the conservative CPU transform
extent limit and remains unsupported; no resource budget is raised for testing.

Display and completion are separate lanes. Display samples measure preparation
through `show()` return, with zero full-frame downloads. Completion samples
add a native resource drain without readback and include CPU time through the
drain. Service time excludes cadence waiting; release-to-return and
release-to-completion include scheduling debt. Completion deadlines are judged
at completion. Warmup debt is reset before measurement. Physical scanout
latency is unknown in both lanes. Display polling cannot establish completion.

Pixel validation runs separately at matched ticks against the independent CPU
screen. Validation hashes and device/probe identities accompany asset digests.
Samples are buffered and serialized after timing; observation overhead can
still affect scheduling and is disclosed. Process CPU on software Vulkan also
includes software driver workers. Device bytes count FreeJ payload allocations,
not all driver memory. Peak RSS is a high-water mark, not a leak measurement.

`--quick-high-resolution` uses short diagnostic counts at both resolutions.
`--stress 3000` adds a separate two-output resize, source replacement and detach
cycle, verifies the changed extent and source identity, and compares every
validated frame. Its streaming observations are untimed. Inspect host resident
memory and device bytes after warmup and across matching size phases; a rising
trend requires investigation. API validation layers and hardware validation
must be reported as unavailable when the host does not supply them.

Retain `checks.json`, raw JSONL, `summaries.json`, `report.json` and `table.md`
with the exact executable, plugin and build-cache digests. Tables report median
and range across repetitions, nearest-rank p50/p95/p99, misses and changes from
off. Requested Vulkan with CPU fallback and zero GPU draws is CPU work; a
presentation count alone never qualifies GPU acceleration. Preserve failures
and unknown hardware alongside successful software checks.

## Automatic eligibility

The shipped physical qualification table is empty. `auto` retains CPU rendering
for untested hardware; recognized software adapters are rejected explicitly.
Forced Vulkan remains available for diagnostics and installed pixel checks.
Ordinary startup, CPU-only builds, strict static, reference exports and WASM
retain their CPU defaults. There is no per-launch performance benchmark or
customer telemetry.

A future class must match the backend, device model and driver version, require
SDL's hardware-only adapter selection and pass draw validation. Attachment
checks the newly created device identity again; probe results cannot admit a
different or software device. Each frozen frame also checks its size and
features: alpha, history, transforms, CPU effects, planar inputs, Picture and
multiple outputs require explicit coverage. Unknown features stay on CPU.
Readiness and a driver name alone do not establish benefit.

Reviewed class data must contain at least 60 warmup and 600 measured frames in
three matched repetitions. All pixel/recovery gates must pass, display-only
downloads must be zero, memory must be stable and deadline misses must not
increase. The moving multilayer workload must reduce median CPU time by at
least 15% **or** p95 completion time by at least 10%. The single-layer control
must not regress p95 completion by more than 5%. Exact boundaries are included;
unknown, incomplete or noisy results remain explicit opt-in. Test qualification
records are passed only to the isolated matrix evaluator and are never shipped.
Records also require retained physical hardware provenance and measured GPU
frames, draws and presents covering every moving-workload sample, with no CPU
fallback frames. Warmup activity and software results cannot satisfy these gates.

The available Debian x86_64 software measurements establish no eligible class:
forced p95 completion regressed all twelve scene/size pairs. Only 1080p single,
tiles and history had measured GPU draws; the other forced workloads performed
CPU composition, including all 4K cases. Vulkan stress payload/RSS medians were
stable, while CPU/auto showed small resident growth requiring investigation
before qualification. Physical x86_64/ARM64 benefit remains unknown.
