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

During the initial capture, the runner explicitly reports the absence of
`linux-reference.json`. Retrieve and review the original native Linux output,
then freeze its `scenes` object as that file before renderer extraction. Do not
regenerate the golden from the extracted renderer. With the golden present,
every normalized byte must match on every later execution.
