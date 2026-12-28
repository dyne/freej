# Local show reference identities

Before comparing show output, freeze the inputs and identify each executable
separately. `tests/reference-workload.py` records a versioned local JSON manifest
and verifies it against the current files. It uses only Python's standard
library and Git. It runs each explicitly supplied local CLI with `--gpu-info`
and `edit capabilities --json`;
it does not render, capture a desktop, measure performance, or contact a service.
Keep the specification, manifest, supplied archive and generated media outside
the source checkout. They can contain private paths. Do not commit supplied
projects, their scripts, captures or reference videos.

```bash
python3 -B tests/reference-workload.py record --spec /private/identity-spec.json \
  --output /private/identity.json
python3 -B tests/reference-workload.py verify /private/identity.json
ctest --test-dir /path/to/build -R '^reference-workload-identity$' \
  --no-tests=error --output-on-failure --output-junit /private/identity-tests.xml
```

The specification has this structure. Every file path must refer to an existing
local file. Populate the expected input digests independently before recording;
verification is an integrity check, not a signature or proof of authenticity.

```json
{
  "schema": 1,
  "archive": {
    "path": "/private/project.zip",
    "sha256": "expected archive SHA-256",
    "script_member": "splash.js",
    "cues_member": "cues.csv"
  },
  "brief": {"path": "/private/brief.md", "sha256": "expected brief SHA-256"},
  "scripts": [{
    "id": "literal30", "path": "/private/show30.js",
    "quality": "full-quality", "origin": "archive-generated", "adapter": "literal"
  }],
  "media": [{
    "id": "desktop", "path": "/private/desktop.png", "origin": "synthetic",
    "generator_files": ["/private/fixture-generator.js", "/private/reference.rgb"]
  }],
  "executables": [{
    "id": "clean", "path": "/path/to/build/src/freej", "origin": "clean-build",
    "build_binary": "/path/to/build/src/freej", "build_dir": "/path/to/build",
    "source": "/path/to/source",
    "sdk_files": ["/path/to/toolchain.cmake", "/path/to/sdk/provenance.json",
                  "/path/to/bundle/lib/libfrei0r-bundle-static.a"]
  }],
  "unknowns": {
    "native_windows": {"value": null, "reason": "native installation unavailable"},
    "original_desktop": {"value": null, "reason": "no captured desktop supplied"},
    "physical_gpu": {"value": null, "reason": "no physical device run"}
  }
}
```

Use separate executable entries for a staged CLI and a fresh build. The staged
entry's `build_binary` names its producer's binary; their SHA-256 must agree.
The CMake cache must belong to the declared source root and identify a static
Release build with the bundled frei0r provider. Preserve the actual build
command, successful build result, relevant SDK archives/provenance, CLI output
and comparison evidence beside the manifest. Include toolchain, engine and
effect-bundle provenance in `sdk_files`, including the actual bundle archive.
The CLI must report its own executable hash, bundled provider and registered
Sobel; the provider's archive hash must match a supplied SDK file.
A binary hash and local cache establish
byte identity and declared lineage; they cannot independently attest which
commit was compiled. That remains an explicit unknown in each executable entry.

The manifest stores every archive member's name, size and digest, numeric cues,
the expected brief/archive digests, script/media hashes and origins, complete
CMake cache flags, SDK file hashes, CLI GPU report and current Git identities.
Native Windows installation, original desktop and physical GPU evidence remain
explicitly unknown in this host-only lane. A CPU-only CLI report does not
identify a Vulkan driver or establish GPU execution. A separate software shader
diagnostic does not establish SDL renderer behavior.

For the full-quality Plan B lane, the generated file must end with the exact
archive script bytes. Its only prefix is the 30 or 60 Hz indexed header with
`live=0`, `showFps=0` and all 128 × 40 luminance cells, optionally preceded by
one of the two audited Linux constructor wrappers (`linux-id` or
`linux-srcalpha`). The SRCALPHA wrapper changes only that show's VectorLayer
attachment. It does not change FreeJ's global defaults. Arbitrary prepended
code, altered suffixes, truncated luma, live clocks and reduced launcher Play
cannot claim full quality. Record reduced Play separately with
`quality: "reduced-play"` and `origin: "launcher-play"`. Such an entry never
serves as a full-quality reference. This check freezes script structure and
input identity; image dimensions, decoded pixels and choreography still require
the separate normal-show frame oracle. Synthetic cell luminance does not
reproduce the Windows image scaler.

Dirty source identity is reproducible: hash the bytes from
`git diff --binary HEAD --`, enumerate `git ls-files --others --exclude-standard -z`
in byte-sorted order, and record each untracked file's relative path, byte count
and SHA-256. Hash the canonical JSON object with keys `tracked_diff_sha256` and
`untracked` using sorted keys, ASCII escaping and separators `,` and `:`. The
manifest preserves this object and its digest, so untracked deliverables are
part of the candidate. Keep build products, private fixtures and evidence out
of the source tree. Any changed source, executable, SDK, media, script or cache
invalidates dependent recorded evidence; rerecord only after inspecting the
change and rerunning the affected checks.

This correctness lane makes no native Windows, physical GPU, display cadence
or throughput claim. Future device validation needs separate authorization,
the installed native revision and actual draw/readback evidence. Follow
[GPU benchmarks](gpu-benchmarks.md) for that later procedure, including clearing
software ICD overrides and selecting a GPU-capable dynamic build.

## Normal-show frame oracle

Keep the literal generated show, the Linux ID-only control and the Linux
SRCALPHA control as separate files. The literal Windows filter selector can
fail on Linux with `script_error` and `filter not found: builtin:sobel`. Record
the actual status and diagnostic. The ID-only control can run successfully
while hiding the desktop behind transparent vectors; a successful tool exit
cannot make those black frames a full-quality reference. Keep live=1 and
launcher Play results separate from the indexed live=0, showFps=0 lane.

Generate and inspect both normal contact sheets before exporting. Use the
unchanged original script suffix and the explicitly labeled SRCALPHA Linux
adapter from the fixture procedure. From the directory holding those inputs:

```bash
freej edit preview --show alpha30.js --size 1920 1200 --fps 30 \
  --frames 0,15,36,72,105,135,165,198,225,255,285,299 -o sheet30.png
freej edit preview --show alpha60.js --size 1920 1200 --fps 60 \
  --frames 0,30,72,144,210,270,330,396,450,510,570,599 -o sheet60.png
# Inspect opening, scan, gathering ridges, fingerprint, wordmark and return.
# Compare each sheet with the separately retained host reference of that rate.
# Use new destination names; do not overwrite or regenerate reference goldens.
freej edit render --show alpha30.js --size 1920 1200 --fps 30 \
  --duration 10 -o output30.mkv
freej edit render --show alpha60.js --size 1920 1200 --fps 60 \
  --duration 10 -o output60.mkv
```

Then run the independent decoder checks from the source checkout. Every output
directory below must be new and have an existing parent:

```bash
python3 -B tests/reference-frames.py images \
  --reference /private/host-sheet30.png --actual /private/sheet30.png \
  --output /private/sheet-comparison30
python3 -B tests/reference-frames.py images \
  --reference /private/host-sheet60.png --actual /private/sheet60.png \
  --output /private/sheet-comparison60
python3 -B tests/reference-frames.py movies \
  --first /private/output30.mkv --second /private/output60.mkv \
  --opening-rgb /private/reference.rgb --output /private/frame-comparison
ctest --test-dir /path/to/build -R '^reference-workload-(identity|frames)$' \
  --no-tests=error --output-on-failure --output-junit /private/reference-tests.xml
```

The image command compares decoded RGBA exactly and writes a paired image,
an absolute RGB difference image and metrics. Compare against both host sheets
to retain the scan, fingerprint and wordmark witness; comparing the two new
movies to each other alone could accept a shared rendering defect. The normal
preview sheet includes thumbnails and frame-number labels. Its dimensions are
distinct from the native export canvas, and labels differ between rates.

The movie command requires RGB FFV1 at native 1920 × 1200, exactly 300 and 600
decoded pictures and ten seconds. It checks every presentation timestamp
against its indexed sample rounded to the nearest container timestamp unit,
strictly increasing timestamps and an excluded ten-second
endpoint. It streams all decoded RGBA bytes, retains every frame's hash,
compares all 300 common timestamps exactly, checks both openings against the
synthetic raw RGB and verifies exactly 27 full-width top rows and 37 bottom
rows of the terminal color. The two terminal pictures must also match. It
emits a paired sheet of common native samples, absolute differences and a JSON
report containing maximum/mean absolute channel errors, counts outside the
zero-error limit, worst coordinates and all mismatches. Successful raw decoding
and exact byte counts are required; metadata alone cannot satisfy the oracle.

Exit 0 means the selected comparison passed. Exit 1 means picture, geometry,
sample count or clock mismatch. Exit 2 means a tool or local file failed. Keep
the report, independent probe JSON, decoder errors, original movie bytes,
reference digests, exact commands, UTC observations and build/input identities.
The regression CTest uses small synthetic FFV1 fixtures and checks corrupted
channels, hidden RGB and alpha, wrong openings, dimensions, cadence, counts,
endpoints, margins, tool failure and decoder cleanup. Full-size show results
remain local evidence rather than checked-in private media.

This compares final composed exports. For bgra/rgba storage it also compares
stored alpha; for bgr0/rgb24, the decoder supplies opaque alpha and cannot
establish source-alpha preservation. The report identifies this distinction.
It does not inspect unpublished internal vector buffers, reproduce a Windows scaler,
prove native Windows presentation or measure playback performance. It changes
no blend defaults, geometry, filters, quality settings or GPU eligibility.
