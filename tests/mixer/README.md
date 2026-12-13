# Original Linux mixer reference

This fixture exercises the production `Blitter::prepare_frame`, `draw_sdl`
and `draw_linear` without a window, device, producer thread or script.
`setup_sdl_blits` and `setup_linear_blits` select the original SDL, RGB,
SRCALPHA and NEG operators. No rendering code is copied into the test.

Follow INSTALL to configure the compatibility SDK, then build normally and run:

```sh
ctest --test-dir build -N -R '^mixer-reference$'
ctest --test-dir build -R mixer-reference --output-on-failure --no-tests=error
```

`reference.py` creates a 3x2 RGBA PNG using Python's standard library, with
top row `(0,255,0,255)`, `(255,0,255,0)`, `(0,0,255,128)` and bottom row
`(255,255,0,64)`, `(0,255,255,255)`, `(255,255,255,255)`.
Frames are generated in code: opaque red 6x4 and opaque blue 4x2. All inputs
have two sentinel pixels after each row. SDL outputs also have two sentinel
pixels after each row; linear output follows Blitter's tight destination-stride
contract. Sentinel checks detect writes into padding. Captures omit padding.

The 6x4 canvas starts opaque red. SDL, RGB and NEG place blue at `(1,1,4,2)`
at opacity 0, 128 and 255. SRCALPHA places the PNG at `(1,1,3,2)` at the same
opacities. Mixed aspect ratios use contain `(1,0,4,4)`, cover `(2,0,2,4)` and
stretch `(0,0,3,4)`. Clipping uses `(-1,-1,4,2)`; outside uses `(7,0,4,2)`.
The final pair draws red then blue and deliberately reverses that order.

Hand checks use native ARGB words: zero opacity retains `ffff0000`; opaque
blue produces `ff0000ff`; half blue produces `ff7f0080`. NEG complements all
four source bytes, so its opaque endpoint is `00ffff00` and midpoint is
`7fff8000`. The transparent PNG pixel retains red and its opaque green pixel
becomes `ff00ff00`. Contain leaves rows 0 and 3 red; clipping paints only
columns 0..2 in row 0. Reversal changes overlap `(1,1)` from blue to red.

Every scene is executed in two fresh processes, normalized to RGBA bytes in
row-major order and saved under `build/tests/mixer-reference-evidence`.
`capture.json` contains the visible bytes and SHA256 of `capture-1.txt` plus
the PNG hash. The focused CI step emits the compact JSON and hashes to its log
and retains the evidence artifact with compiler/package identities.

`linux-reference.json` freezes the 19 scenes captured before any production
renderer extraction. It came from Linux compatibility run
[`49134028621`](https://github.com/dyne/FreeJ/actions/runs/49134028621), job
`151143534086`, using candidate `80aa967907d6f89164cba8746c7b2c92072e2b46`
and test merge `19cf4609c8dc7c9de2a5adf9f9030076d8c81aa3` (tree
`5915cbe72293e3ca3e58865442a521eb466c46c2`). The full compatibility suite
and separate focused `mixer-reference` invocation passed; both independent
native captures matched. The normalized `capture-1.txt` SHA256 is
`5c9ae4a62f5a995bacf4aa96e5d1ddc5694011923ce0ac8450e0d9fd7fbb0740`;
the generated PNG SHA256 is
`bfc98cfa53710e645eded812d0427c9155df486656aa5bfa1f64bad1ee25a94d`.
The original compact capture JSON SHA256 is
`b889638371909cde0038321c6766ccc5412b53809796688ef7eb3c95e5a244c6`.
Every normalized byte must match this frozen original on later executions.
Do not regenerate the golden from the extracted renderer.

Both root builds also register `mixer-portable`. It compiles the same fixture
source with `FREEJ_PORTABLE_MIXER_TEST` and calls `freej_mixer::Renderer::render`
from the production `freej_mixer` object target. Its public `mixer.h` includes
only SDL and standard C++ headers plus the existing layout math. `Draw` borrows
native ARGB8888 frames with explicit dimensions/pitch, placement, fit, operator
and opacity; a span executes in bottom-to-top order. The caller owns inputs and
the target surface for the call, initializes the canvas, and handles the returned
operation error. Reuse a Renderer to retain scaling/opacity scratch storage.
Input and output buffers must be distinct. No device, script or window is needed.

The Linux Blitter delegates placement, clipping, row/SDL opacity and pixel blits
to this module while retaining callbacks for all its existing operators. Its
NEG callback uses the same four-byte negation as the portable renderer, including
the alpha byte. The linear Blitter retains its existing tightly packed target
contract; the portable path additionally accepts padded target rows.

```sh
ctest --test-dir build -R 'mixer-(reference|portable)' -V --output-on-failure --no-tests=error
ctest --test-dir build-win -R mixer-portable -V --output-on-failure --no-tests=error
```

In addition to the unchanged 19 original captures, both drivers write an ordered
three-input sidecar. Base red fills the canvas, blue movie stretches into the
rightmost two columns, and the asymmetric PNG covers `(1,1,3,2)`. The Python
check derives its exact expected pixels from frozen `SRCALPHA-255` with those
two opaque blue columns; it does not generate a new baseline. The portable
driver sends all three draws in one ordered call. Source and target padding
remain guarded. CI logs both exact comparator summaries, normalized captures
and the generated production object/consumer provenance; Linux additionally
retains final link commands showing the mixer object in libfreej.
