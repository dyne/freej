# Independent rendering controls

`tests/workload-controls/` contains twelve independent JavaScript scenes. Each
uses three indexed samples at 30 Hz through normal `freej edit render`, at its
declared native surface size. They are short stage controls, with no supplied
project or desktop. The full reference show remains a separate input and oracle.
Neither these controls nor their high resolution variants establish full show
fidelity, playback cadence, performance, or acceleration.

Every vector control includes the same opaque still beneath its transparent
native-size vector surface. This resets the composition background each sample
and prevents the Linux canvas's retained history from accumulating antialiased
or translucent pixels. It is an explicit additional still and blend operation,
also measured by the one-still baseline; it is not an implicit clearing change
to the renderer.

| Control | Deliberate operation | Additional work / boundary |
|---|---|---|
| one-still | One immutable asymmetric PNG | Image loading and composition |
| two-stills | Two native-size PNGs, second at 0.5 opacity | Composition order and opacity |
| scaling | One still placed at half width and height | Scaling and placement |
| still-sobel | One native-size still with registered Sobel | Packing and plugin dispatch |
| changing-input | Moving rectangle, with the same Sobel | Mutable Cairo source; includes raster and conversion |
| parameter-filter | Still with three explicit brightness values | Parameter updates and plugin dispatch |
| moving-paths | Exactly 40 moving three-point paths per sample | Fractional width 1.5, native-size canvas |
| tiny-strokes | 100 short strokes, width 0.25 | Fractional coverage, no geometry reduction |
| gradients | Three-stop linear gradient | Construction and raster are separately labeled in diagnostics |
| translucent-overlap | Two overlapping rectangles at alpha 128 | Painter order and source alpha |
| glow | Four translucent strokes at widths 24, 12, 6, 2 | Layered strokes; separate from mask blur |
| blur | Radius-six alpha-mask blur in a color group | Existing Cairo mask operation; no frei0r filter |

The matrix has 60 cells. All twelve controls run at 1280 × 720, 1920 × 1080
and 1920 × 1200 with a Cairo build and the registered filters. Nine unfiltered
controls also run separately at 2560 × 1440 and 3840 × 2160. The six remaining
cells explicitly report unsupported filter geometry. Each filtered cell checks
only its required registered ID: Sobel for still/changing input, brightness for
the parameter control. Missing Cairo or the required bundled registration also
produces explicit unsupported cells. The directory profile's build-hash IDs
are unverified by this runner; they are labeled separately from an absent
bundled registration. A display-name match does not establish identity. An unsupported
cell never resizes its input or executes a substitute. Its status is separate
from an executed test, failure, or CTest skip.

The bundled-only `workload-filter-boundary` native test invokes the shared
`FilterChain` entry point directly. It rejects null pixels, short/zero/negative
strides, extents below eight, nonmultiples of eight, extents above 2048, 1440p
and 4K. Valid padded inputs at widths 8, 16 and 2048 must preserve every input
and padding byte and yield exact inverted RGB with unchanged alpha. The ordinary
directory-provider profile does not register this bundled identity test.

Run the registered checks with the normal build's matching SDK tools on PATH:

```sh
ctest --test-dir build -R '^workload-(controls-contract|controls-matrix|filter-boundary)$' \
  --no-tests=error --output-on-failure --output-junit controls.xml
```

For retained evidence in a chosen directory, invoke the matrix directly:

```sh
python3 -B tests/workload-controls.py --freej build/src/freej --cairo 1 \
  --platform Linux --ffmpeg /path/to/matching/ffmpeg \
  --ffprobe /path/to/matching/ffprobe --evidence /path/to/evidence
```

The CTest wrapper also accepts `FREEJ_WORKLOAD_FFMPEG` and
`FREEJ_WORKLOAD_FFPROBE` for explicit tool selection. Each invocation gets a
fresh evidence directory. `latest.json` locates its report. Reports retain the
source/dirty candidate, executable, decoder, provider, media and script hashes,
commands, exits, native sample layout, per-frame hashes, traces, and explicit
unsupported reasons. The exports remain lossless FFV1. The one-still result is
compared to independent source bytes; static scenes must remain identical and
each changing scene must change all three samples. Every effect must visibly
differ from that same-size still baseline. The middle brightness value is
deliberately neutral and must instead match the baseline exactly. Substituting
the opaque baseline for a vector, opacity or filter control fails even though
the output is nonblank. Missing expected stages, blank outputs, dropped
diagnostic records and host-clock evidence also fail checks.

Three `run(0)` returns must reconcile with four diagnostic intervals: the first
is classified as setup, and the fourth is the terminal tail after the returns.
There must be exactly three completed writer operations, each accounting for
one native-size four-byte-per-pixel output. Writer spans can cross return
intervals or finish in the terminal tail. Their source-picture association
remains explicitly unknown; interval IDs are not encoded sample indices.

The runner injects `FREEJ_TEST_STATS_CLOCK=step` in each child process. Its
diagnostic clock is synthetic. Counts and bytes describe observed operations;
they do not establish stage speed, elapsed host work or a CPU/GPU improvement.
Overlapping asynchronous work can leave interval attribution incomplete even
when every record is retained and all writers complete. Reports retain the
incomplete interval count separately from dropped records and do not claim
complete interval timings.
Native Windows presentation and physical device completion remain unverified.
For any future authorized hardware collection keep paced, uncapped,
present-only and completion scenarios separate and use the physical-host
procedure in `gpu-benchmarks.md`. Do not interpret software-device timing as
hardware evidence or use these controls to populate automatic eligibility.
