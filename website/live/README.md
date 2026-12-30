# FreeJ WASI for browsers and Node

This package renders live RGBA frames with SpiderMonkey, FreeJ's Cairo vector
painter, and 172 CPU frei0r effects. OpenGL and OpenCV are excluded.
The WASI module has no preopened filesystem or browser DOM. Vector drawing,
frei0r generators, filters, mixers, and alpha compositing are available.
Native movie, image, audio, text and device layers are outside this runtime.

## Embed FreeJ in a page

Save this as `index.html`. The hosted player draws a pulsing circle.

```html
<script type="module" src="https://dyne.org/freej/freej-live/embed.mjs"></script>
<freej-player>
  <script type="application/freej+javascript">
    function scene(frame, seconds) {
      return frame.vector(g => {
        g.color(0x20b0a0ff)
        g.circle_fill(160, 96, 42 + 12 * Math.sin(seconds * 3))
      })
    }
  </script>
</freej-player>
```

Serve the directory over HTTPS or run `python3 -m http.server 8000` and
open `http://localhost:8000/`. To keep the scene in a file, move the
function to `scene.js` beside your page and use these two lines instead.

```html
<script type="module" src="https://dyne.org/freej/freej-live/embed.mjs"></script>
<freej-player src="./scene.js"></freej-player>
```

Load the module once per page. Each player starts at 320 × 192 and 25 fps.
Set `width` and `height` in multiples of 8 from 8 to 1024. Removing a
player stops its worker. Scene URLs must share the page's origin.
For playback controls, use [the JavaScript API](#control-playback-from-your-page).

## Hosting

The hosted player follows the current [FreeJ site](https://dyne.org/freej/).
It fetches the [WASI module](https://dyne.org/freej/freej-live/freej-web.wasm)
automatically. The binary alone needs a WASI host.

To pin a build, pick a [WASI web release](https://github.com/dyne/freej/releases?q=freej-wasi-web).
Extract `freej-wasi-web.tar.gz` beside your page and use
`src="./freej-wasi-web/embed.mjs"` on the module script. The
<a href="./examples/embed.html">standalone example</a> uses local files.
For a minimal deployment, copy these four assets from the same release.

| File | Serve as | Purpose |
| --- | --- | --- |
| `embed.mjs` | `text/javascript` | Registers `<freej-player>` |
| `player.mjs` | `text/javascript` | Controls playback and paints the canvas |
| `worker.mjs` | `text/javascript` | Runs scenes off the main thread |
| `freej-web.wasm` | `application/wasm` | FreeJ, SpiderMonkey and the effects |

Keep all four files together. For scripted downloads, replace `TAG` in
`https://github.com/dyne/freej/releases/download/TAG/freej-web.wasm`
with the full `freej-wasi-web-…` tag. The GitHub release redirect can
block browser requests across origins. Use the Pages URL above for embeds.

To serve a pinned copy through [jsDelivr](https://www.jsdelivr.com/?docs=gh),
commit the four files to a public GitHub repository and use
`https://cdn.jsdelivr.net/gh/OWNER/REPO@COMMIT/embed.mjs`. Its GitHub
endpoint reads files from the repository tree. Release attachments alone
won't appear there.

For a separate asset host, allow cross-origin requests for all four files.
If you set a Content Security Policy, allow the host in `script-src` and
`connect-src`, WebAssembly compilation via `'wasm-unsafe-eval'` in
`script-src`, and `blob:` in `worker-src` for the
[cross-origin worker](https://developer.mozilla.org/en-US/docs/Web/API/Worker/Worker).
Self-hosting on the page's origin avoids the blob worker.

## Run the examples

Extract the package and serve the directory over HTTPS or local HTTP:

```sh
python3 -m http.server 8000
```

Open `http://localhost:8000/examples/`. The page has a scene from an inert
HTML script element and a scene fetched from a file on the same origin.
The <a href="./examples/controls.html">interactive example</a> uses mouse and touch input,
page controls, and a timed loop.
The <a href="./examples/svg.html">retained SVG example</a> rotates the named bolt in its
embedded artwork and recolors the square when you click it. Its
<a href="./examples/bolt-washer.svg">SVG source</a> shows the anonymous shank
and the washer's two contours under the named bolt group.
The liquid emblem scene is also included as `examples/liquid-emblem.js`.

Open the <a href="./examples/delivery.html">preview and recording example</a>
to run an exact 12-frame procedural sequence. Set the renderer independently
of the output and rate.

| Example URL | Output |
| --- | --- |
| `examples/delivery.html?renderer=cpu&output=preview&fps=30` | Indexed CPU preview |
| `examples/delivery.html?renderer=webgl2&output=preview&fps=60` | Forced WebGL 2 preview |
| `examples/delivery.html?renderer=cpu&output=record&fps=30` | Recording without a canvas |
| `examples/delivery.html?renderer=webgl2&output=combined&fps=60` | Preview plus recording |

Choose **Run 12 frames**. **Stop** cancels the sequence. A forced WebGL
probe failure offers **Run on CPU** to replay the same output and rate.
If a frame recovers after a WebGL error, the status shows the worker
diagnostic and offers the same CPU replay. The status uses successful
bitmap transfers and fallback counters to distinguish WebGL preview,
CPU recovery and mixed delivery. **Auto** retains CPU behavior. A
writer-only sequence uses CPU pixels even if a WebGL capability probe
succeeds. The preview and downloaded sequence use straight RGBA8 at
320 × 192. The download name includes the selected rate.

Use the SDK FFmpeg CLI to wrap the downloaded bytes in a lossless
Matroska file. Match the rate to the download and choose a new output
path:

```sh
ffmpeg -n -f rawvideo -pixel_format rgba -video_size 320x192 \
  -framerate 30 -i freej-320x192-30fps.rgba -c:v ffv1 -pix_fmt bgra demo.mkv
ffmpeg -n -v error -i demo.mkv -pix_fmt rgba -f rawvideo decoded.rgba
cmp freej-320x192-30fps.rgba decoded.rgba
```

Node 24 runs the same scene without a native FreeJ installation:

```sh
node examples/render-node.mjs examples/scene.js frame.rgba 1.25
node examples/render-node.mjs examples/retained-svg.js svg-frame.rgba 0.5
```

The example writes one 320 × 192 frame as tightly packed straight-alpha RGBA
bytes, in top-to-bottom row order.

To save 300 frames at 30 fps, pipe the sequence into the SDK FFmpeg binary
on your path. Choose a new output file. Use `live` in place of `render` to
pace the stream for a real-time consumer. Both produce the same frame times.

```sh
node examples/render-node.mjs examples/scene.js --frames 300 30 render | \
  ffmpeg -n -f rawvideo -pixel_format rgba -video_size 320x192 -framerate 30 -i - -c:v ffv1 -pix_fmt bgra scene.mkv
```

The example writes raw frames to standard output. FFmpeg owns the destination.
Check both processes before using the file, since a broken pipe or script
error can leave a shorter file.

## Start a scene from JavaScript

Use your own canvas with `playFreej`. This example imports a local copy.
For the hosted player, import `https://dyne.org/freej/freej-live/player.mjs`.

```html
<canvas id="output" width="320" height="192"></canvas>
<script id="show" type="application/freej+javascript">
  function scene(frame, seconds) {
    const ink = frame.vector(g => {
      g.color(0x20b0a0ff);
      g.circle_fill(160, 96, 42 + 12 * Math.sin(seconds * 3));
    });
    return Math.floor(seconds) % 2 ? frame.filter(ink, "invert0r") : ink;
  }
</script>
<script type="module">
  import { playFreej } from "./player.mjs";
  const player = playFreej(document.querySelector("#output"), document.querySelector("#show"));
  window.addEventListener("pagehide", () => player.stop(), { once: true });
</script>
```

For a file, change the inert script element to:

```html
<script id="show" type="application/freej+javascript" src="/scenes/show.js"></script>
```

`playFreej(canvas, scene, options)` also accepts
`{text: "..."}` or `{url: "..."}` as its scene argument. URLs resolve against
the page and must match its scheme, hostname and port. It starts immediately.
Scene JavaScript runs in SpiderMonkey. The page supplies time and presents
completed frames on its canvas.

## Control playback from your page

Use `createFreejPlayer(canvas, scene, options)` to start only when your app
calls `play()`. Both constructors return the same controls. They work with
page buttons, a framework component, or calls from your own JavaScript.

```js
import { createFreejPlayer } from "./player.mjs";

const canvas = document.querySelector("#output");
const player = createFreejPlayer(canvas, {url: "./scenes/show.js"}, {
  fps: 25,
  duration: 8,
  loop: true,
  onEnded: () => console.log("Finished")
});

document.querySelector("#play").onclick = () => player.play();
document.querySelector("#pause").onclick = () => player.pause();
document.querySelector("#stop").onclick = () => player.stop();
document.querySelector("#loop").onchange = event => player.setLoop(event.target.checked);
window.addEventListener("pagehide", () => player.stop(), {once: true});
```

| Option or control | Behavior |
| --- | --- |
| `play()` | Starts a fresh scene after construction or stop. Resumes the current scene and time after a pause. |
| `pause()` | Freezes the displayed frame and scene clock. Keeps the worker and scene state for resume. |
| `stop()` | Releases the worker and resets playback. The last displayed frame stays on the canvas. |
| `fps` | Target frame rate from 1 to 60. Defaults to 25. |
| `renderer` | `cpu` (default), `webgl2`, or `auto`. Independent of playback rate and output. |
| `rendererStatus()` | Snapshot of the requested renderer, selection state, selected renderer, and any diagnostic code and message. |
| `duration` | A positive duration in seconds. Omit it for continuous playback. |
| `loop`, `setLoop(enabled)` | Loop across the duration, or let playback end there. Defaults to false. Looping requires a duration. The clock wraps to the start, and scene variables and effect state carry over. |
| `onFrame(seconds)` | Called after each frame is painted, with the time passed to the scene. |
| `onEnded()` | Called when a timed scene finishes with looping disabled. |
| `onError(error)` | Called when scene loading or rendering fails. Defaults to `console.error`. |

WebGL 2 uses a private canvas in the worker and presents to the caller's
existing 2D context, or opens one after selection. Each tick evaluates the
scene once and preserves script order for effect setup, control validation
and CPU plug-in updates. The worker validates a frame-local graph, uploads
referenced CPU pixels as needed, and runs `frame.over`, `frame.blend`,
`frame.color` and eligible spatial operations in straight-alpha integer textures.
Each color operation rounds to bytes before the next operation samples it.
The final texture goes directly to a separate display pass. If the scene
exceeds the worker's 32 MiB logical texture budget, WASI materializes the
same evaluated frame for presentation. Try
`examples/color.html?renderer=webgl2` or `examples/?renderer=auto`.

Choose `renderer: 'cpu'` to skip WebGL setup and `renderer: 'webgl2'` to request
the WebGL worker explicitly. A forced request reports a failed probe via
`onError` before playback. In this release `auto` selects CPU. The 54 measured
browser cohorts supplied no qualified route. A ready probe reports
`webgl2-unqualified`, and an unavailable probe reports its failure reason.
Both CPU and WebGL 2 playback require the module worker. Stopping and playing
again starts a new worker with the same renderer option.

A lost context, failed GPU pass or expired GPU fence can send the evaluated
frame's CPU pixels to the canvas. `rendererStatus().recovery` reports the
failure, and indexed delivery exposes it as `renderer.lastRecovery`. A forced
WebGL session keeps its selection and can rebuild textures and programs when
the context is available again. An automatically selected presenter closes
after its first failed submission or publication. Both status APIs report CPU
and `webgl2-session-disabled` until the session ends. The retiring tick uses
the already evaluated frame and keeps separate preview and writer bytes.
A fresh session repeats the renderer decision. On this release only isolated
tests can exercise an eligible automatic route.

Frames that cannot be delivered report an error through `onError`. A change to
the canvas backing width or height ends the current session with
`canvas-resized`. Call `play()` to start at the new extent. During forced
WebGL recovery an expired fence keeps the previous texture pool retired until
its GPU work finishes. The output storage and transfer buffer are available
before GPU submission.

Give the player the full canvas drawing area when using WebGL 2 presentation.
A supplied 2D context may already be bound. The player restores its drawing
properties after each frame, and the canvas clip needs to cover the full frame.
Scale the canvas with CSS to change its on-page size while keeping the scene's
logical resolution. The optional frame counters report uploads, composition
passes, `color_passes`, `transition_passes`, `generation_passes`, `spatial_passes`, `plugin_updates`,
`svg_rasters`, `svg_unpacks`,
total draws, allocated texture bytes, peak texture storage, fallbacks,
worker bitmap transfer and logical canvas presentation. Bitmap transfer byte
counts remain unknown because the browser manages its internal copies.

The worker combines consecutive brightness, contrast and saturation edits into
one draw for each group of up to eight. Each edit still rounds and clamps its
logical byte values. Keying, spatial effects, transitions, shared intermediates
and CPU-produced plugin results separate runs. `color_passes` reports the
submitted draws. Indexed delivery observes the final logical bytes.

The worker reuses texture slots after the last sampling command in its
ordered WebGL context. It waits for the frame fence before accepting a new
frame into that pool. A retained SVG raster has an immutable identity for its
asset, raster revision and output extent. Multiple placements can use one
upload. Edits produce new rasters, and the bounded packed cache skips repeated
conversion to the worker's BGRA format on holds. The counters report whole SVG
rasters and SVG conversions separately from actual texture uploads. Ordinary
CPU sources can reuse an upload while all packed bytes match, including hidden
RGB. Resize, context loss and retirement clear the source entries with the
textures. The worker reserves matching textures before recording draws and
uses separate scratch where the texture budget allows.

`frame.svg(asset, placement)` samples the retained SVG raster in a destination
box. The optional object accepts integer `x` and `y`, `width` and `height`
(defaulting to the frame extent), byte `opacity` (0–255), boolean `flipX` and
`flipY`, clockwise `rotate` (0, 90, 180 or 270), and viewport
`crop: [left, top, right, bottom]` with exclusive right and bottom edges.
The source axes flip before rotation, then the image scales to the box.
Sampling uses destination pixel centers, with an exact tie choosing the
higher oriented source coordinate. A zero-sized box or zero opacity contributes
transparent pixels. `asset.hitTestPlaced(x, y, placement)` maps logical canvas
coordinates to that same sampled pixel. It retains the SVG bounding-box pick
rule, including transparent holes. The separate `hitTestPixels` and
`renderElement` methods continue to use their SVG raster coordinates.
`svg_placement_passes` reports submitted WebGL placement draws.

Open `examples/svg.html?placement=bitmap&renderer=webgl2` to move the rendered
bolt and select the recolorable square. For an authored path, stroke, mask, or
arbitrary rotation, edit the SVG document.
A changed source can replace its old upload without discarding other sources.
When the pool is full, an unused cached source can make room for a draw.
Texture counters include retained GPU slots. The worker owns at most one
byte copy per cached input position.

Use `rendererStatus()` and `frameStats()` to investigate an unsupported
extent, a lost context or a byte-budget fallback. Compare with
`renderer: 'cpu'` at the same logical size, inputs and timing. A
presentation draw can consist of a CPU result uploaded for WebGL display.
Composition, generation and effect counters identify device work for
those stages. Preview with no writer is the download-free comparison.
Display-and-write may require a readback for the writer. Local SwiftShader
checks verify API behavior and exact pixels. Physical speed, power and
scanout are unknown.


The packaged `deployment.json` records SHA-256 fingerprints of the delivered
files. Packaged examples and the VitePress demo use the current fingerprint in
asset URLs. A changed WASI binary changes the worker and player URLs as well.
Serve these URLs with the query string included in the cache key. The files
also retain their stable names for existing embedders and Node.

## Render at 720p or 1080p

Open the <a href="./examples/hd.html">HD canvas example</a> to choose
1280 × 720 or 1920 × 1080 and compare CPU with WebGL 2. Click the preview
to place the highlight in the scene. The canvas can scale independently
with CSS while the scene, pointer coordinates and RGBA frames stay at
the selected resolution.

```js
const player = createFreejPlayer(canvas, {url: "./examples/hd-scene.js"}, {
  hd: true, width: 1920, height: 1080, renderer: "webgl2", pointer: true
});
player.play();
```

Pass the same `hd`, `width` and `height` options to `renderFreejFrames`
for indexed delivery, including a writer without a canvas. In Node use
`runtime.load(source, width, height, {hd: true})`. With an admitted HD
canvas, the browser player applies the requested backing dimensions after
the worker loads successfully. CSS alone changes the on-page size.
Without HD opt-in the existing 8–1024 dimensions in steps of eight apply.
HD accepts only the two listed extents. Both modes allow 16 frame nodes.
An explicit HD extent with HD disabled produces a size error.

The HD player checks inline and fetched JavaScript in UTF-8 bytes before
passing it to the worker. The two MiB mailbox also includes the runtime
bootstrap, so the script itself must fit in the remaining space. Fetches
stop when the body exceeds that limit or the session is stopped. An
oversized script or a fetched script with invalid UTF-8 reports
`canvas-hd-source`.

HD scenes support the built-in generators, composition, transitions,
color operations and spatial filters with tightly packed RGBA8 output.
For example, use `frame.source()`, `frame.solid()`, `frame.over()` and
`frame.blur()`. The HD reactor rejects Cairo layers, SVG assets and
frei0r plugins because their allocation or stride requirements are not
covered by its HD reservation. These features remain available within
the ordinary canvas limits.

The worker reserves the WASI frame storage and CPU recovery space before
evaluating the scene. Host admission accounts for linear memory, staging,
presentation and independent writer buffers within 256 MiB. WebGL checks
texture, viewport and framebuffer limits and bounds its logical device
payloads to 64 MiB. An unsupported extent or device produces an error
before the player resizes the canvas. A graph that needs more textures
than the pool can hold uses the same evaluated CPU frame at full size.
`auto` retains the CPU selection policy.

`player.memoryUsage()` returns the active HD worker's host and device
accounting or `null` after stop. HD indexed sequences include the last
accounting snapshot in their progress. The host peak includes allowances
alongside the observed WASM pages. The device peak counts logical textures
and reserved output payloads. Browser-internal copies and retained frames
owned by your callbacks are outside these counters.

## Send mouse and touch input

Enable `pointer: true` to forward canvas Pointer Events from a mouse, pen, or
touchscreen. Put any border or padding on a wrapper so the canvas bounds match
its drawing area. Use `touch-action: none` on the canvas if it should consume
touch gestures that would normally scroll the page.

```js
import { playFreej } from "./player.mjs";

const player = playFreej(document.querySelector("#output"), {url: "./scenes/show.js"}, {
  pointer: true
});

// The page can also send an action from a button or another control.
document.querySelector("#center").onclick = () =>
  player.sendPointer({type: "click", x: 160, y: 96});
```

The scene receives events in `frame.pointerEvents`, in arrival order, once
per frame. The actions are `pointerdown`, `pointermove`, `pointerup`,
`pointercancel`, and `click`. The `x` and `y` coordinates are in canvas pixels
from the top left, even when CSS scales the canvas. Events also carry the
browser's `pointerId`, `pointerType` (`"mouse"`, `"pen"`, `"touch"`, or
`""`), `button`, and `buttons`. For manual input these fields default to
`0`, `""`, `-1`, and `0`. Manual events work independently of the
`pointer` option. `sendPointer()` returns false while stopped or paused.
Consecutive moves from the same pointer are combined. The queue keeps up
to 256 events and drops the oldest if full.

```js
let x = 160, y = 96, color = 0x37c8bcff;
function scene(frame, seconds) {
  for (const event of frame.pointerEvents) {
    x = event.x;
    y = event.y;
    if (event.type === "click")
      color = color === 0x37c8bcff ? 0xf29d54ff : 0x37c8bcff;
  }
  return frame.vector(g => {
    g.color(color);
    g.circle_fill(x, y, 18 + 5 * Math.sin(seconds * 2));
  });
}
```

## Scene API and layers

Define a synchronous `scene(frame, seconds)` function and return a layer from
that frame. The first playback frame has time 0. A layer covers
`frame.width × frame.height`. Both dimensions must be multiples of 8 between
8 and 1024. A frame can build up to 16 layers, effects, and composites in total.

| Operation | Return value and arguments |
| --- | --- |
| `frame.vector(draw)` | A VectorLayer. The synchronous `draw(g)` callback starts with a transparent Cairo surface. |
| `frame.svg(asset)` | An SVG layer for the current frame. Construct `new SvgAsset(xml)` once per scene and keep its editable parts. |
| `frame.generator(id, controls = {})` | A GeneratorLayer rendered by the named frei0r generator. |
| `frame.source(seed = 0xff000000)` | A procedural layer with native checker and coordinate pattern. |
| `frame.solid(rgba)` | A constant layer from an unsigned integer in straight `0xRRGGBBAA` order. |
| `frame.filter(layer, id, controls = {})` | A new layer with one frei0r filter applied to the input. Verified invert0r and Sobel providers can use a WebGL pass. |
| `frame.invert(layer)` | A new layer with each straight RGB byte replaced by `255 - channel`. Alpha is copied. |
| `frame.sobel(layer)` | A new layer with a per-channel 3×3 Sobel gradient. The first and last rows and columns are copied, and alpha is preserved. |
| `frame.mix(id, layers, controls = {})` | A new layer produced by a two- or three-input frei0r mixer. The input array supplies the plug-in's input order. |
| `frame.over(background, foreground, opacity = 1)` | A new layer with source-over alpha compositing. Opacity is in `[0, 1]`. |
| `frame.blend(mode, source, destination, opacity = 255, clip)` | A new layer using one of the explicit LINEAR byte operations below. Opacity is an integer in `[0, 255]`. |
| `frame.color(mode, layer, controls = {})` | A new layer using one of the native straight-RGBA8 color operations below. |
| `frame.transition(mode, first, second, controls = {})` | A new layer transitioning from the first input to the second on the supplied scene timeline. |

`frame.invert` and `frame.sobel` use the portable operations directly. Both
process RGB under zero alpha. Sobel clamps the sum of the absolute horizontal
and vertical gradients to 255 in each RGB channel. The methods have no
controls and work in CPU playback and Node as well as WebGL 2.

Existing calls to `frame.filter` with `invert0r` or `sobel` can use the same
operations when the WebGL 2 worker records a frame. The runtime verifies the
linked bundle and source digests, the canonical descriptors and the provider
versions, RGBA layout and zero controls. Other providers, copied or replaced
descriptors and unaudited bundles use their original CPU callbacks. Ordinary
CPU playback also calls the original frei0r implementations. A downstream CPU
consumer can materialize the recorded operation. Recovery uses the same scene
evaluation and retains any CPU plug-in outputs already produced that tick.
Host embeddings can set `substituteAuditedEffects: false` on
`createSceneRuntime` to keep the original catalog callbacks when recording
a frame graph.

An eligible, reachable filter uses one `spatial_passes` draw when the worker
submits it to WebGL 2. `plugin_updates` counts actual frei0r update calls.
The retained canvas display pass is counted separately from the filter draw.
The packaged scene `examples/audited-filters.js` alternates between the two
catalog providers. Load it in `createFreejPlayer` with `renderer: "webgl2"`
to exercise both passes, or use the default CPU renderer to replay the same
scene through the original providers.

The checker interprets the uint32 seed bytes from low to high as the red X
offset, green Y offset, blue checker parity offset and straight alpha. The
supplied scene clock is truncated to nanoseconds, then divided into whole
milliseconds. Each step advances the phase modulo 256. Calling at the same
time reproduces the same bytes across holds, seeks and restarts. Solid layers
preserve RGB even when alpha is zero. The opt-in WebGL 2 renderer draws these
layers into scene textures with no source pixel uploads. Calls to
`frame.generator` still invoke the selected frei0r provider in scene order,
including when its layer is unused.

Try <a href="./examples/procedural.html">Procedural sources</a> for a checker
and solid layer fading through color correction and source-over. The Cairo
foreground toggle adds a moving raster. Use `?renderer=webgl2` to run the
display path with zero frame-pixel uploads in the procedural case and one
raster upload per moving foreground frame. For indexed Node replay, run
`node examples/render-node.mjs examples/procedural.js --frames 120 30 > procedural.rgba`
from the package directory.

`frame.blend` accepts `add` (saturated addition), `subtract` (source minus
destination, clamped to zero), `difference` (absolute difference), and
`multiply` (saturated byte product). It applies the operation to all four
straight RGBA channels, including alpha. Opacity fades the result toward
the destination after the operation saturates. If supplied, `clip` is
`[x, y, width, height]` in canvas pixels using signed 32-bit integers and
nonnegative dimensions. Pixels outside the clipped rectangle keep the
destination's bytes. Other mode names raise a scene error.

`frame.color` uses the same operation IDs and control defaults as native
Picture operations. Each call starts with its mode's defaults.

| Mode | Controls |
| --- | --- |
| `native:brightness` | `amount` in `[-1, 1]`, default `0`. Adds a signed byte offset to each RGB channel. |
| `native:contrast` | `amount` in `[0, 2]`, default `1`. Scales RGB around byte value 128. |
| `native:saturation` | `amount` in `[0, 2]`, default `1`. Scales RGB around integer luma. |
| `native:chroma-key` | `key` is an RGB array of three numbers in `[0, 1]`, default `[0, 1, 0]`. `threshold` and `softness` are both in `[0, 1]` and default to `0`. |

Controls must be finite numbers in range. Brightness, contrast and saturation
clamp the resulting RGB channels to bytes and preserve alpha. Chroma key uses
the largest channel distance from the quantized RGB key. Pixels at or below
the threshold become transparent, and softness ramps the existing alpha back
to its full value above the threshold. The key preserves RGB even when the
resulting alpha is zero.

```js
const cutout = frame.color('native:chroma-key', input, {
  key: [0, 1, 0], threshold: 0.08, softness: 0.19
});
const graded = frame.color('native:brightness', cutout, { amount: 0.10 });
return frame.over(background, graded);
```

`frame.filter(layer, 'brightness', {p1: 0.5})` and
`frame.mix('saturation', [first, second])` still use their frei0r providers.
Try the packaged <a href="./examples/color.html">color and key example</a>, or render
the same scene from the package directory with
`node examples/render-node.mjs examples/color.js color.rgba`.

`frame.blur(layer, radius = 0)` applies the native Gaussian to a current-frame
layer at its existing extent. Radius is an integer from 0 to 8. Radius zero
returns the input layer itself. The horizontal and vertical passes each
round to bytes with Q14 coefficients. The filter samples the nearest edge
pixel outside the image and treats all straight RGBA channels independently,
including hidden RGB. The WebGL path keeps the rounded first pass on the
device. This operation is separate from Cairo mask blur and frei0r filters.

`frame.convolve(layer, "sharpen")` and `frame.convolve(layer, "edge")` apply
the two built-in 3×3 convolution presets. For a custom operation pass
`{ weights, bias = 0 }` as controls. Weights are nine signed 16-bit Q8
integers in row-major order. Bias is a signed 32-bit Q8 value added to each
RGB sum before rounding and saturation. A weight of 256 represents 1.
Samples clamp to the nearest edge pixel and alpha is copied from the center
sample. The same stencil applies to hidden RGB. Kernels whose largest possible
sum plus the rounding offset exceeds signed 32-bit bounds are rejected.

`frame.glow(layer, controls)` places a tinted halo behind a layer. The byte
`threshold` defaults to 192 and selects bright source pixels by max(R,G,B).
The byte `spread` defaults to 48 and extends a linear ramp below that
threshold. Source alpha scales the mask, so hidden RGB emits no glow. The
clamped Gaussian `radius` defaults to 4, runs from 0 to 8, and rounds after
each axis. The byte `gain` defaults to 255 and controls halo opacity. At
gain zero the input layer is returned directly. The `color` is a packed
RGB integer, default `0xffb05b`. Radius zero skips the blur. Final
composition keeps the original straight RGBA where the halo has zero
alpha, including hidden RGB.

Try the packaged <a href="./examples/glow.html">Orbital glow</a> demo. Click
the canvas or the Glow control to compare the same strokes with the halo
on and off.

`frame.transition` accepts `native:crossfade`, `native:wipe-left`,
`native:wipe-right`, `native:wipe-up`, `native:wipe-down` and
`native:luma-matte`. The wipe names select the corresponding native coordinate
test. The left and up variants admit pixels from coordinate zero as progress
increases, and the right and down variants use the reversed coordinate.
`native:luma-matte` requires a third layer in `controls.matte`. Its straight RGB
determines when the second source appears. The matte alpha is ignored. Every
input must be a layer of the current frame at the canvas extent.

Set `controls.start` (default `0`) and `controls.duration` (default `1`) in
seconds. The WASI host converts the supplied scene time, start and duration
independently to signed 64-bit nanoseconds. It multiplies each nonnegative
finite number by a billion and rounds to the nearest integer, with positive
half ties rounded up. Values outside the signed range and durations that
round to zero raise a scene error.

Before or at start the result copies the first source. At or after the end
it copies the second. Both copies preserve all four channels, including
hidden RGB. Between endpoints, progress is
`floor((clock - start) × 65536 / duration)` in integer nanoseconds. A
zero progress value still copies the first source. Holds, repeats and
backward seeks use their own supplied timestamps. Swapping the input
layers reverses their roles.

Try <a href="./examples/transition.html">Sun to moon</a> for playback and live
transition selection. Add `?renderer=webgl2` to run the same scene with
resident transition and color passes. To sample the indexed sequence from the
package directory, run `node examples/render-node.mjs examples/transition.js --frames 120 30 > transition.rgba`.

Layer handles are valid for their current frame. The same effect in the same
call slot retains its state between frames. Controls left out of later frames
keep their previous values until the slot changes. An effect can be referred
to by its registry ID or by prefixing it with `builtin:`. All controls use
the stable IDs `p1`, `p2`, and so on listed below.

See the <a href="./svg-reference.md">SVG layer and element reference</a> for
part selection, paint and geometry edits, coordinate spaces, and snapshots.

| Type | JavaScript value |
| --- | --- |
| Boolean | `true`, `false`, or a number in `[0, 1]` |
| Number | A number in `[0, 1]` |
| Color | `[red, green, blue]`, each component in `[0, 1]` |
| Position | `[x, y]`, each coordinate in `[0, 1]` |
| String | A string, up to 4096 UTF-8 bytes |

### VectorLayer drawing target

Coordinates and lengths are in pixels. Angles and rotations are in radians.
Colors are numeric `0xRRGGBBAA` values or `r, g, b, a` byte arguments
where supported. `fill()` and `stroke()` use the current color.

| Purpose | Operations |
| --- | --- |
| Clear and color | `clear([rgba])`, `color(rgba)` or `color(r,g,b[,a])`, `push_color()`, `pop_color()` |
| Paths | `beginPath()`, `moveTo(x,y)`, `lineTo(x,y)`, `quadraticCurveTo(cx,cy,x,y)`, `bezierCurveTo(c1x,c1y,c2x,c2y,x,y)`, `closePath()`, `rect(x,y,w,h)`, `arc(x,y,r,start,end)` |
| Painting | `fill()` or `fill(r,g,b[,a])`, `stroke()` or `stroke(r,g,b[,a])`, `fillRect(x,y,w,h)`, `circle_fill(x,y,r[,rgba])`, `erase()`, `trimStroke(start,end[,offset])` |
| Stroke and fill styles | `setFillRule("nonzero" or "evenodd")`, `setLineWidth(w)`, `setLineCap("butt", "round", or "square")`, `setLineJoin("miter", "round", or "bevel")`, `setMiterLimit(n)`, `setLineDash(lengths[,offset])`, `setDashOffset(offset)` |
| Transforms | `save()`, `restore()`, `translate(x,y)`, `scale(x,y)`, `rotate(angle)`, `transform(xx,yx,xy,yy,x0,y0)` |
| Clip, groups and masks | `clip()`, `beginGroup()`, `endGroup([opacity])`, `beginMask()`, `endMask()`, `blurMask(radius)` |
| Gradients | `beginLinearGradient(x0,y0,x1,y1)`, `beginRadialGradient(x0,y0,r0,x1,y1,r1)`, `addGradientStop(position,rgba)`, `useGradient()` |

### Low-level JavaScript

Import `createSceneRuntime` from `scene-runtime.mjs` to render on demand.
Pass a compiled `WebAssembly.Module`. In Node, pass a `node:wasi` Preview 1
instance as the second argument. In the browser the default is the bundled
WASI host. A runtime supports one `load(source, width, height)` call.
`frame(seconds)` returns a new `Uint8ClampedArray` of straight RGBA pixels.
`effects()` returns the same machine-readable registry as `effects.json`.

Build recipes, dependency pins, and source are in the
[FreeJ repository](https://github.com/dyne/freej).

### Rendering and watching the same sequence

After loading a scene, call `runtime.renderFrames` to deliver an exact sequence.
Provide a `write` callback for recording, a `present` callback for display, or
both. Each callback receives RGBA bytes, the zero-based index and the scene
time in seconds. The following example previews the frames on a canvas while
writing raw RGBA to an open writable stream.

```js
await runtime.renderFrames({
  mode: 'live', frames: 300, fps: 30,
  present: bytes => context.putImageData(new ImageData(bytes, width, height), 0, 0),
  write: bytes => stream.write(bytes)
})
await stream.close()
```

The default `mode: 'render'` runs as fast as both consumers allow. `'live'`
paces presentation against a monotonic clock. Either mode delivers every
index exactly once on success. A slow sink delays the next frame. The
presentation copy can be modified or transferred independently. Pass an
AbortSignal as `signal` to stop between operations. The caller owns stream
finalization and cleanup on error. Use a video encoder in the write callback
when a container is needed. The interactive player retains its existing
requestAnimationFrame loop.

In the browser, import `renderFreejFrames` from `player.mjs` to use the
same indexed delivery with a worker canvas preview. Pass a canvas for
preview, `write` for recording, or both. Without a canvas, pass `width`
and `height`. The renderer (`cpu`, `webgl2`, or `auto`), pacing mode
(`render` or `live`), and outputs are independent options.

```js
import { renderFreejFrames } from './player.mjs'

const controller = new AbortController()
const result = await renderFreejFrames({ url: './scenes/show.js' }, {
  canvas, renderer: 'webgl2', mode: 'live', frames: 300, fps: 30,
  signal: controller.signal,
  write: bytes => stream.write(bytes)
})
await stream.close()
```

Canvas preview precedes the optional `present(pixels, index, seconds)`
callback, and that callback settles before `write(pixels, index, seconds)`
starts. The preview callback can mutate or transfer its own bytes. Set
`canvas.hidden` while a byte consumer is active to suspend canvas updates
at the next frame and continue delivering every indexed picture.

On success the result gives `status: 'completed'` and counts for
`completed` frames, canvas frames `displayed`, callbacks `presented`,
and writer callbacks `written`. The callback counts include only settled
successes. On failure or cancellation, the rejection's `cause` is the
original error or signal reason and `progress` holds the same counts with
`status: 'failed'` or `status: 'aborted'`. An in-progress callback settles
before delivery stops, so callbacks that can block on I/O should handle
the signal themselves. A new call opens a fresh scene session. To inspect
frame traffic, set `frameStatsLimit` and read `result.frameStats` or
`error.progress.frameStats`.

### Frame traffic

Set `frameStatsLimit` to an integer from 1 to 10000 in the player options
or in the third argument to `createSceneRuntime(module, host, options)`.
Inspect the capture with `player.frameStats()` or `runtime.frameStats()`.
The default limit is zero and the accessor returns `null`.

The snapshot contains totals, a bounded prefix of finished frames, the latest
finished frame and the identities of in-flight frames. Each sample has an ID
within that player or runtime, its scene time, and an index for an indexed
sequence. Totals include frames outside the retained prefix. The snapshot
reports omitted frames, counter saturation, and outcomes for finished frames,
including failed work and dropped or cancelled presentation.

Copies into and out of WASM memory, the independent display copy in dual-output
sequences, worker buffer transfers, display and writer callbacks, and Canvas 2D
presentation are separate operations. Counts use the logical byte lengths at
these boundaries. Canvas presentation counts submission to Canvas 2D. Callback
counts describe invocation with owned bytes. The browser compositor, physical
display and encoder internals are outside this accounting. An in-flight worker
request terminated before delivering a message is cancelled, with no received
transfer or presentation attributed to it.

The worker keeps texture preview and owned RGBA8 output as independent
demands. A texture-only preview performs zero explicit downloads. A
pixels-only frame follows the CPU path. A combined frame uses the frozen CPU
result for a short graph, or can read the final integer texture once on devices
that support exact byte readback. The readback preserves straight RGBA and is
counted independently from preview. CPU recovery uses the same scene
evaluation, with separate byte arrays when both outputs need CPU pixels.

The WebGL presenter counts logical RGBA8 scene texture storage once per
successful allocation. Reusing the texture charges only each frame's upload.
Totals sum allocations across worker sessions, including restart. They exclude
the private 2 × 2 probe, other browser resources and unknown browser copies.
The texture count describes allocated storage, rather than currently resident
memory or transferred bytes.

Automatic selection counts one fallback if a failed probe selects CPU. A
successful but unqualified probe and a direct CPU request each count zero
fallbacks. A worker's setup counts enter the totals as soon as reported and
appear on its first requested frame if there is one. Scene seconds identify
render input. The counts contain no timing or GPU performance measurements.
