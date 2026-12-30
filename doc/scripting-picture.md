# Picture operations in JavaScript

`Picture.native(id, inputs, params)` opts into FreeJ's private native operations.
It also runs on CPU-only builds, without a GPU or a frei0r provider. Plugin
selection through `Picture.filter`, `Picture.mix` and `Picture.transition`
continues to use the exact catalog IDs. Native IDs are separate from that catalog.

| ID | Ordered inputs | Parameters (defaults) |
| --- | --- | --- |
| `native:source` | `[]` | Required integer `width`, `height`; uint32 `seed` (4278190080) |
| `native:solid` | `[]` | Required integer `width`, `height` and uint32 `color` in straight `0xRRGGBBAA` order |
| `native:brightness` | `[A]` | `amount` in [-1,1] (0) |
| `native:contrast`, `native:saturation` | `[A]` | `amount` in [0,2] (1) |
| `native:chroma-key` | `[A]` | RGB `key` ([0,1,0]), `threshold`, `softness` in [0,1] (0) |
| `native:gaussian-blur` | `[A]` | Integer `radius` in [0,8] (0) |
| `native:convolution3x3` | `[A]` | Nine signed Q8 `weights` (identity) and Q8 `bias` (0), or `preset` (`sharpen` or `edge`) |
| `native:glow` | `[A]` | Integer `radius` (4), byte `threshold` (192), `spread` (48), `gain` (255), and RGB24 `color` (0xffb05b) |
| `native:crossfade`, `native:wipe-left`, `native:wipe-right`, `native:wipe-up`, `native:wipe-down` | `[A,B]` | `progress` in [0,1] (0) |
| `native:luma-matte` | `[A,B,matte]` | `progress` in [0,1] (0) |

Native inputs must have identical dimensions, each axis 1..8192, with at most
64 MiB of packed pixels per image. They do not inherit frei0r's multiple-of-eight
or 2048-pixel limits. Source dimensions are independent of any input. The source
uses the supplied sample clock and seed, never wall time. It emits R from x,
G from y, a blue checker and alpha from the seed's high byte. Its millisecond
phase wraps at 256. Native clocks must fit signed 64-bit nanoseconds.
A solid source emits the same color at every coordinate and sample time,
including RGB at zero alpha.

Parameters use the same live functions and typed saved keys as plugins; unknown
names, invalid types, ranges and future key values fail explicitly. Functions
are evaluated once per shared node per sample, on the JS owner. Source dimensions
must be supplied at construction (constants or saved keys). `set` replaces the
map; omitted optional parameters return to defaults. `progress(value)` replaces
a native mixer's progress. `sample`, `render`, `reset` and `dispose` have the
same lifetime contract described below. A graph may contain at most 64 operations
on any path, including a generator; cycles fail before control evaluation.

Native crossfade uses rounded Q16 mixing and exact endpoints. Wipes select
discrete pixels; matte uses encoded RGB luma. Color math preserves straight
alpha and hidden RGB; chroma key changes alpha only. Blur uses a finite separable
Gaussian with clamped edges, rounding after each axis on all four channels.
Convolution takes nine row-major signed 16-bit integers and a signed 32-bit
bias. A Q8 value of 256 represents 1. Omitted weights use 256 at the center
and zero elsewhere, with bias defaulting to zero. A preset supplies its own
weights and bias. The stencil samples the nearest edge pixel outside the
image, rounds RGB to the nearest byte with half ties rounded up, saturates
to [0,255], and carries through the center pixel's alpha. The stencil also
processes hidden RGB.

The combined accumulator must satisfy
`abs(bias) + 255 * sum(abs(weights)) + 128 <= 2147483647`.
When controls vary, the weights and bias resolved for each sample are checked
together before rendering. Live functions are deferred until sampling or
rendering.

Glow builds a mask from source alpha and max(R,G,B). Pixels at or above
the threshold contribute their full alpha. Spread extends a linear ramp
below the threshold, in byte values. A spread of zero makes a hard cutoff.
The clamped Gaussian radius ranges from 0 to 8. Radius zero skips the blur;
gain zero preserves every source byte. Gain scales the blurred mask by
`gain / 255`. The halo uses the supplied `0xRRGGBB` tint and sits under
the original image with straight-alpha composition. Fully transparent
source pixels emit no halo, and hidden RGB is preserved where halo alpha
is zero. The same controls are available as `frame.glow` in the web player.

With explicit Vulkan selected, a live native output can execute eligible native
regions on resident GPU textures. Controls resolve once on the JS owner before
the graph is handed to the native host. Plugins always receive owned CPU bytes.
A shared node executes once per sample; a GPU result needed by multiple CPU
nodes is materialized once. Contiguous native regions keep their intermediate
pixels on the device. A lone native operation immediately followed by a CPU
consumer stays on CPU; a visible native output can remain on GPU. Native color,
source and spatial execution additionally requires the GPU effects build switch.
L9 transitions retain their independent capability.

The CLI default is `--gpu off`. Automatic selection keeps CPU rendering for
unqualified devices; no physical class currently qualifies. A successful
`--gpu-info` probe does not show that this graph ran on GPU. Check nonzero
`gpuNodes` and transfer counters from `picture_trace()` after rendering;
CPU fallback reasons and null observations must remain explicit.

From the installed JavaScript directory, compare the same script:

```bash
freej --gpu off -c -s 80x60 -j examples/gpu-native-effects.js
freej --gpu vulkan -c -s 80x60 -j examples/gpu-native-effects.js
```

It renders 24 native source/brightness frames, prints its trace and calls
`quit()` (startup script exit 1). The GPU example requires a GPU-enabled
compatibility build with `FREEJ_GPU_EFFECTS=ON`. The same script works on
CPU-only builds with `--gpu off`. A final `sample()` is a CPU consumer and can
download; keep pixel validation separate from the display transfer check.
For staged examples and diagnostics, read `doc/native-profiles.md` in the source
checkout or `share/doc/freej/native-profiles.md` in a regular installation.
The static archive carries that guide at `examples/native-profiles.md`.

Before processing a plugin, the implementation validates the complete graph,
chooses regions, reserves bounded GPU targets and accounts for future uploads.
Resource pressure, unavailable native ownership and graphs beyond the GPU arena's
256-node capacity select CPU execution before processing. The existing limit of
64 operations on any path also applies to CPU graphs; their total node count
is not limited by the GPU arena. A failure after a plugin propagates without
evaluating that plugin again. Native GPU rendering performs no full-frame
download unless a CPU consumer explicitly needs those pixels. GPU texture results
are copied into the owned logical canvas for presentation, never read from a
swapchain. A screen used as input freshly composes only its ordinary layers. Broad ordinary
stacks replay on CPU in ordered batches of at most 256 contributions, carrying
owned pixels forward without feeding a source again. The existing aggregate
64 MiB raw-snapshot budget and native image limits still apply.

A successful `render(screen, clock)` publishes an owned full-canvas override.
Ordinary clear and presentation ticks retain it without a CPU shadow or readback.
`sample(clock)` evaluates once at the requested clock and returns packed CPU
pixels; GPU regions synchronize only where that CPU consumer requires them.
A failed replacement leaves the previous successful override visible. Disposal,
actual garbage collection, execution unload and successful resize retire the
owner. Retirement composes the current ordinary layers once from blank, including
an empty stack. An older owner's disposal cannot clear a newer publication.
A worker without native GPU ownership evaluates on CPU and hands off owned bytes;
only the native owner publishes them. A newer publication supersedes older
pending work. If the already evaluated CPU result cannot be admitted for upload,
that output uses the existing CPU window presentation path. There is no stateful retry after a GPU submission failure.

The private diagnostic `picture_trace()` reports the last graph's planned and
executed order, CPU/plugin/GPU counts, and measured graph upload/download counts
and bytes. It excludes the separate ordinary compositor's presentation of a CPU
result. On a device observation failure, transfer fields are null instead of
claiming zero work. Graph preparation and validation failures precede execution;
the diagnostic is not an installed SDK interface. Its `finalizedOperations`
counter records actual Picture native-object finalizers; `gc()` requests a full
collection on the JS owner.
Plugin-only graphs preserve the original finite double clock range; internal
nanosecond publication metadata saturates for larger clocks.

This example runs with no plugin dependencies. From the JavaScript directory,
run `freej --gpu off -c -s 17x9 -j examples/native-picture.js`.

```js
include("lib/picture.js");
var source = Picture.native("native:source", [], {width:17, height:9, seed:0xff102030});
var grade = Picture.native("native:brightness", [source], {amount:0.1});
var frame = grade.sample({frame:12, cadence:{num:25, den:1}});
echo(JSON.stringify(frame));
grade.dispose(); source.dispose();
```

Start with `doc/editing-guide.md` in Git or `examples/editing-guide.md` in the static archive to run a saved wipe and the corresponding live fader.

Include `lib/picture.js` from the installed JavaScript directory. `Picture.catalog()`
returns the same capability document as `freej edit capabilities --json`. IDs are
exact provider IDs such as `builtin:invert0r`; controls use one-based `pN` IDs.
Directory builds use the catalog's `directory:<digest>` IDs. Named transitions
require the bundled catalog; missing dependencies are reported by ID.

```js
include("lib/picture.js");
var output = new Screen(); // current screen
// A and B are opened, attached, running layers of the same dimensions.
var fader = 0;
var join = Picture.transition(A, B, {style: "wipe-left", progress: function () { return fader; }});
var finished = Picture.filter(join, "builtin:invert0r", {});
var clock = 0;
var trigger = new TriggerController();
trigger.frame = function () {
    finished.render(output, {frame: clock++, cadence: {num: 25, den: 1}});
};
register_controller(trigger);
// Set fader from a keyboard, MIDI or OSC callback. Hold, reverse or replace it.
// On exit remove the controller, then dispose finished and join.
```

`Picture.filter(target,id,params)` accepts a live layer, another operation's
result or an initialized screen. `Picture.mix(id,[A,B],params)` and mixer3's
`[A,B,C]` preserve explicit input order. Sources use existing generator layers;
no matte is synthesized. Each operation owns one native instance. Inputs are
immutable snapshots; a shared graph node is evaluated once per sample. Canvas
dimensions must match and satisfy the plugin's construction restrictions.

`render(screen,clock)` samples the graph and presents its full-canvas result after
the screen's ordinary layer stack. Call it from a frame callback to follow live
sources. The last sample remains visible until replaced or disposed. Only one
sample owns a screen at a time; the last successful render wins. The source
layers stay attached and their audio and worker clocks continue normally.
Layer filters precede layer transforms; a Picture graph's layer source reads
that filtered source before transforms. A screen source freshly composes the
ordinary transformed layer stack, excluding the previous Picture sample. This
permits final-picture filtering without feeding the last rendered result back
into itself. Screen input/output uses FreeJ's native packed pixel layout; the
shared frei0r adapter receives top-first BGRA bytes with straight alpha.

`sample(clock)` returns `{width,height,pixels}` for inspection, with packed BGRA
words on the supported little-endian release target. Use `render` for live
output. Clocks are nonnegative finite seconds or `{frame,cadence:{num,den}}`.
Parameters can be typed constants, live functions receiving `(seconds,clock)` when sampled, or saved controls
`{value,interpolation,keys:[{at:{num,den},value}]}`. Numeric keys support `hold`,
`linear` and `ease-in-out`; other types require `hold`. A transition's progress
has the same forms and must evaluate into `[0,1]`. `node.progress(value)` replaces
a transition fader. Generic `node.set(params)` replaces the parameter map.
Keys are ordered by exact rational time. Frame clocks also select keys exactly
and keep rational time until the final interpolation ratio. `Picture.valueAt`
evaluates a saved control with the same clock contract. Numeric seconds retain
ordinary floating-time interpolation.

Styles are `dissolve` (`builtin:xfade0r`), `wipe`/`wipe-left`, `wipe-right`,
`wipe-up`, `wipe-down` and corresponding `push` names. Wipes and pushes bind to
`builtin:sleid0r_<style>`, numeric `p1`, in the running catalog. For wipe-left,
incoming pixels enter from the right. Wipes and pushes select A at 0 and B at 1.
The native xfade0r dissolve retains its integer `/256` rounding on all channels,
including alpha and endpoint attenuation; scripts and saved edits use the same bytes.
Every style checks its catalog kind and progress control before use.

`reset()` reconstructs that placement on its next sample. Temporal plugins must
then be replayed from the stable origin at the original cadence with identical
inputs and controls. Unclassified/nondeterministic plugins retain their catalog
limitations; a frozen clock alone does not reset plugin history. `dispose()` is
idempotent, releases the native instance and clears its last output screen.
Disposing an older output cannot clear a newer output's sample. Unloading its show
also retires that show's screen sample at the next presentation tick.
When a Picture sample retires, that tick recomposes the ordinary layers from a
blank surface, including regions without a layer.
Dispose output nodes before their inputs. Re-entry creates fresh nodes; disposed
or detached sources fail explicitly. Reset or unload the show to stop its source
workers and controllers through the normal show lifecycle.

`Picture.placement(occurrenceId,plugin,params,clock)` emits an L4 saved filter
placement. Append it in order to a clip's `effects` (clock `local` or `project`),
a track's `effects`, `master_effects.before_titles`, or
`master_effects.after_titles`. Legacy `effects` still run last. Layer source
filtering corresponds to clip filtering; filtering a mix result corresponds to
processing that composite/track; filtering the screen corresponds to the master
picture. The saved renderer applies its own transforms, titles and audio timing.
No live graph silently changes saved placement order.

`Picture.savedTransition(id,outgoing,incoming,{style,overlap,from,to,easing})`
emits the saved join record using the same catalog binding, ordered inputs and
`p1` mapping. `overlap` is rational seconds; valid trimmed handles are required.
The saved validator checks occurrence identities, domains and overlap. Saved
progress spans first through last overlap frame, including both endpoints;
a one-frame overlap cuts to B. Live functions cannot be serialized: replace them
with constants or saved keyframes. Existing `new Filter`, `add_filter` and
`set_parameter` calls are unchanged.

## Animate timed words with TextLayer

`setCaption(words, style)` lays out one caption phrase and returns
`[width, height]` in pixels. Each word has `text`, `begin`, and `end`.
Use seconds or rational times such as `{num: 6, den: 25}`. Keep the intervals
in order and disjoint. Call `captionAt(time)` with the playback position
for each frame. It returns the zero-based active word index, or `-1` in a
gap or outside the phrase. The phrase is transparent before the first
word and at or after the last word's end. Seeking backwards uses the same
layout and recomputes the highlight from the requested time.

Save this as `caption.js` and run `freej -s 360x640 -j caption.js`. For footage
in a show, add the TextLayer above the video and pass the video's playback
position to `captionAt()`.

```javascript
const caption = new TextLayer();
caption.font("sans:bold");
caption.size(42);
add_layer(caption);
caption.set_blit("SRCALPHA");
caption.start();

const words = [
    {text: "Watch", begin: 0.00, end: 0.52},
    {text: "every", begin: 0.52, end: 0.96},
    {text: "word.", begin: 0.96, end: 1.65},
];
const [w, h] = caption.setCaption(words, {
    width: 332,
    color: 0xffffffff,
    outline: 3,
    outlineColor: 0x10121aff,
    highlight: {color: 0xffe26aff, background: 0x252044f4, scale: 1.18}
});
caption.set_position(14, get_height() - h - 90);

const fps = 25;
set_fps(fps);
for (let frame = 0; frame < 60; ++frame) {
    caption.captionAt({num: frame, den: fps});
    run(0);
}
quit();
```

| To customize | Set |
| --- | --- |
| Base and completed words | Set `color`, optional `spokenColor`, and `outline` in pixels with `outlineColor`. All colors are packed `0xRRGGBBAA`. Set the layer font and size before calling `setCaption()`. |
| Placement within the caption | Set `width`, `align` (`left`, `center`, or `right`), `gap`, or `lineGap`. The layout wraps at word boundaries. Set `breakBefore: true` on a word to start a line. Use `direction: "rtl"` for right-to-left word order with a HarfBuzz-enabled SDL_ttf. Each word is shaped individually. |
| Active word | Set `highlight.color`, `background`, `padding`, `radius`, `underline`, or `underlineWidth`. Use `scale` for the peak size and `duration` for the pop in seconds. Use `scale: 1` for steady highlighting. Neighboring words keep their positions. |

To filter just the active word, add an `effect` to `highlight`. It accepts an
installed unary frei0r `plugin`, its typed `controls`, and the same `tint`,
`padding`, and `opacity` options as VectorLayer effect groups. For example,
use this behind the sharp word for a colored halo.

```javascript
effect: {
    plugin: "builtin:IIRblur", controls: {p1: 0.3},
    tint: 0x40a0ffff, padding: 18, opacity: 0.7,
}
```

Set `placement: "replace"` inside the effect options to use the filtered
ink in place of the sharp fill. The filter starts from the active glyphs
on a transparent surface and runs once per evaluated sample. The other
words and the highlight badge stay outside that input. Use
`freej edit capabilities --json` to check the plugin ID and its controls.

This workflow uses word timestamps supplied by the script. Import the
timings from your captioning workflow and pass each short phrase to
`setCaption()`. A prepared caption keeps its font and layout through
playback. To change either, prepare the phrase again.
