# Windows native playback

The `windows-lite` CMake profile uses the qualified UCRT64 media SDK,
pinned SpiderMonkey stage and a static frei0r bundle. Build the stages with
`tests/windows/build-engine-stages.ps1`; it records source identities,
archive hashes and the generated plugin inventory.

The Windows bundle contains 163 registrations: 103 filters, 12 sources,
47 two-input mixers and one three-input mixer. `plugins.json` records each
registration ID, display name, color model and parameter descriptor.
`manifest.json` identifies the bundle; `omissions.json` explains every
excluded plugin. These configure-time facts are embedded in FreeJ rather
than read from an external plugin directory.

The following optional dependency groups are disabled in this bundle:

| Dependency | Omitted registrations | Cause |
| --- | --- | --- |
| Cairo | cairoimagegrid, cairogradient, mirr0r, shake0scillate, cairoaffineblend, cairoblend | `WITHOUT_CAIRO=ON` |
| gavl | rgbparade, scale0tilt, vectorscope | `WITHOUT_GAVL=ON` |
| OpenCV | facebl0r, facedetect | `WITHOUT_OPENCV=ON` |
| OpenGL | shadert0y | `WITHOUT_OPENGL=ON` |

The producer applies `tests/windows/frei0r-init.patch` to the locked source.
It changes three unconditional no-op initializers (`autothresh0ld`,
`colorenhance`, `pixs0r`) from zero to one to match FreeJ's existing
nonzero success convention. It changes no processing callbacks. The
staged provenance records the applied patch and its SHA256. Actual
initialization failures remain registration errors.

One-layer filter attachment accepts filter registrations only. Sources
and two/three-input mixers have descriptors in the inventory but require
their respective hosts and report an explicit unsupported-kind error on
unary attachment. Unknown IDs report an unknown-registration error.
Filters receive packed straight-alpha BGRA frames through the existing
`FilterInstance` host; RGBA plugins receive explicit channel conversion.
Effects run before placement, source alpha and layer opacity. Filtered
input dimensions must be multiples of eight between 8 and 2048 inclusive;
unsupported geometry reports an error rather than omitting an effect.

`ctest --test-dir BUILD -R '^windows-bundle$' --output-on-failure`
compares all descriptors with the staged inventory, exercises instance
lifetimes and errors, and checks exact captured executable pixels with
external plugin paths empty. It includes two brightness values, a
chromatic RGBA canary and filter-before-opacity composition checks.

## Run a JavaScript show

```powershell
freej -j .\show.js
```

Windows supports `new MovieLayer(filename)`, `new ImageLayer(filename)`,
`add_layer(layer)`, `layer.start()`/`stop()` and `layer.w`/`h`.
`layer.place({x,y,width,height,opacity}, fit)` accepts the existing
`contain`, `cover` or `stretch` fit and opacity from zero to one.
`layer.set_blit` supports `SDL`, `RGB`, `SRCALPHA` and `NEG`.
Create a unary effect with `new Filter("brightness")`, attach it with
`layer.add_filter(effect)` and change it with
`effect.set_parameter(1, 0.25)` or `effect.set_parameter("Brightness", 0.25)`.
Parameter indices start at one. Boolean, number, color, position and string
controls share the native filter host. A filter instance attaches to one layer.
All layer/filter wrappers remain rooted until the show ends, including after
an explicit `gc()`.

`run()` and `run(0)` present one paced frame, so existing finite frame loops
make progress. Positive durations on Windows run playback for that many seconds.
The established Linux `run` callback continues to request one native frame;
portable shows should express timing as explicit frame loops, as the reference
does at 25 fps. `quit()` ends the show. Closing the window also interrupts
busy JavaScript and an active `run`, then releases the runtime and native media.
The first attached movie supplies BASE sound; other movies are silent and use
that clock. Silent movies and early audio EOF retain monotonic progression.

The first loaded source determines the Windows canvas. Local UTF-8 media paths
are resolved from the current directory. The Windows host supports the calls
above; device capture, text, geometry, SVG, PDF, Blender, encoders and controllers
are unavailable and report an explicit backend error. The Linux host retains
its complete existing API and display-name filter aliases. Script file,
syntax, media and plugin errors produce diagnostics. Windows returns zero
for success and one for errors. Linux retains its existing CLI conventions,
including live-show success status one and missing-script status zero with
mandatory diagnostics; its existing recoverable-error behavior is unchanged.

For a visible, audible desktop check, generate sixteen-second local inputs and
copy the exact reference show into their directory:

```powershell
python tests/windows/desktop-fixtures.py --output "C:\Shows\FreeJ demo" --size 640x360
Set-Location "C:\Shows\FreeJ demo"
freej -j .\show.js
```

The reference presents 100 logical control samples over about twelve seconds,
plus startup warmup. It fades SECOND over BASE for six seconds, animates its
brightness through 65 values over 7.68 seconds, then reveals transparent,
half-alpha and opaque PNG regions for the final three seconds. Only the
440 Hz BASE tone should be audible. Close during the fade to
check early termination, then launch again and let the script finish. The show
uses its BASE geometry and also runs on Linux with
`freej -s 640x360 -j show.js`.

`windows-show` executes this same script through each platform's default
`freej -j`. Its small exact lossless fixtures are decoded from the checked
`tests/windows/show-fixtures.json`, so both hosts receive identical bytes
without needing a fixture-generation executable on Linux. Tests sample actual
production viewports after holding each control value for three native
`run(0)` ticks. This preserves Linux's asynchronous native feed semantics while
comparing the same settled render phase on both hosts. All 308 native captures
are retained, and the third tick of each of 100 samples is checked against
independently computed LUT and integer composition pixels, allowing
one byte for SDL alpha rounding. Linux CI retains its full default DIRECTORY
suite with the qualified native brightness module in a fresh HOME, then runs
the same reference using a compatibility build linked to the pinned BUNDLE
archive with an empty HOME and no directory module. Both backend reports and
raw frames are retained. The harness writes identity and pixel reports before
asserting failures; always-run CI steps package the raw captures, reports and
logs in workspace-relative `linux-same-show-*` / `windows-same-show-*` evidence
ZIP artifacts, including when the main suite fails. Windows additionally checks BASE-only emitted
PCM, its master clock, early audio drain and bounded close/error paths.
