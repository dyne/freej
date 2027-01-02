# Analyze an image or screenshot

Use `new ImageLayer("screenshot.png").analyze(options)` in a JavaScript show.
For an existing frame use `analyze_rgba(vector.rgba("straight"), options)`.
Both calls return independent snapshots. Analyze once before the animation
loop and keep the maps or geometry you need. The detector measures visible
structure. It cannot read text or identify a control by name.

## Examine the composition

1. Inspect the source at its intended size. Identify the focal point, supporting
   elements and negative space. Use the brief and visual hierarchy to decide
   what deserves attention. A dense cluster of corners may just be small type.
2. Measure the feature that answers the request. For “where does this panel
   start?” sample its interior color, look up the region ID and report its box.
   Include the source dimensions, top-left origin and units. For “where does
   contrast change?” inspect the local contrast map and thinned edges. These
   values measure pixel differences and cannot establish text accessibility.
3. Check the selection against the image. Preview a thin outline or a few
   markers to catch a neighboring region, a missing hole or a placement error.
   If the user only needs measurements, return them here.
4. For animation, use motion to direct attention. Trace one contour to make
   the focal element bolder, or keep the overlay quieter by showing only its
   corners. Place callouts in negative space. For shared-element motion, pair
   the same feature in both screenshots and verify continuity through the
   transition. Matching by size alone can swap similar controls.

## Choose a feature

| Drawing task | Start here |
| --- | --- |
| Connect wires to corners | Take the strongest `points` in the desired rectangle. Increase `minDistance` to spread them apart. |
| Follow a line or silhouette | Sample `edges` for particle positions. For tangents use `Math.atan2(gy[i],gx[i]) + Math.PI/2` at each edge. |
| Select one interface accent | Sample RGB at an interior pixel and pass that color with `mode:"color"`. Use `labels` to pick only the component under the cursor. |
| Fill an icon or highlight a pane | Choose `mode:"alpha"` for transparent art or `"light"` or `"dark"` for contrast. Trace all contours of a region together with the even-odd fill rule. |
| Turn one screenshot into another | Analyze both once. Match samples by position or by anchor order, interpolate their coordinates, then reverse the same paths to return. |

### Draw inside a selected region

This prints the bounding box of the region containing pixel (40,16) and
highlights it for inspection. Change the sample to a point inside the desired
shape. Use an input at least 41×17 pixels and a canvas matching its dimensions.

```javascript
const image = new ImageLayer("screenshot.png");
const raw = image.analyze({maxRegions:0, maxPoints:0});
const i = 16*raw.width + 40;
const [r,g,b] = raw.pixels.subarray(4*i, 4*i+3);
const map = analyze_rgba(raw, {mode:"color", color:(r<<16)|(g<<8)|b,
                               tolerance:12, minArea:1, maxRegions:256});
const region = map.regions[map.labels[i]-1];
if (!region) throw Error("Sample a visible region or raise maxRegions");
const {x,y,width,height,area} = region;
echo("REGION " + JSON.stringify({x,y,width,height,area}));
if (!region.complete) throw Error("Use the label mask for this complex outline");
const overlay = new VectorLayer(map.width, map.height);
add_layer(image);
add_layer(overlay);
overlay.set_blit("SRCALPHA");
image.start();
overlay.start();
overlay.draw(p => {
    p.clear();
    p.color(0,255,190,154);
    p.setFillRule("evenodd");
    p.beginPath();
    for (const ring of region.contours) {
        p.moveTo(ring[0],ring[1]);
        for (let j=2; j<ring.length; j+=2) p.lineTo(ring[j],ring[j+1]);
        p.closePath();
    }
    p.fill();
});
run();
quit();
```

Save this as `highlight.js` beside `screenshot.png`. For an 800×450 input run
`freej edit preview --show highlight.js --size 800 450 --fps 24 --frames 0 -o selection.png`.
Check the `REGION` line against the highlighted pixels in `selection.png`.

For a moving outline, prefer [batched points](drawing.md#batch-polyline-points)
on supported builds. Build `overlay.path(ring).closePath()` once per ring.
Keep the compound path above for the even-odd fill so holes stay transparent.
For a raster mask test `map.labels[y*map.width+x] === region.id`. A centroid
can lie in a hole. Always check the label when an anchor has to be inside.
Keep a portable copy of the geometry with
`JSON.stringify({width:map.width,height:map.height,points:map.points,regions:map.regions})`.
Omit the typed arrays from JSON to avoid a large object per plane.

## Pixel coordinates and maps

The origin is the upper left of the decoded image before screen placement.
X increases right and Y increases down. A pixel index is `i = y*width+x`.
When drawing a marker at its center use `(x+0.5,y+0.5)`. Contours already
use pixel boundaries, so their coordinates may reach `width` or `height`.
Give source and overlay identical placement or transform both positions
and sizes by the same fit and offset.

| Field | Contents |
| --- | --- |
| `width`, `height`, `stride`, `pixels` | Straight RGBA `Uint8Array`, four bytes starting at `4*i`. Stride is `4*width` bytes. |
| `luma`, `contrast` | Byte planes for alpha-weighted brightness and largest local channel range in a 3×3 window. |
| `gx`, `gy`, `strength` | Signed `Int16Array` Sobel components in −1020…1020 for the strongest channel, plus byte magnitude scaled by 1/4 and clamped. RGB is weighted by alpha. Alpha also participates so a black silhouette has edges. |
| `edges` | Byte plane, 255 on a retained ridge and 0 elsewhere. Thinning keeps a local maximum along the normal. Eight-connected weak responses at least half the threshold survive if linked to a strong response. |
| `points` | Shi–Tomasi corners as integer `{x,y,score}`, strongest first, ties in row order. These describe the entire image independently of the selection. |
| `labels` | `Uint16Array` of retained four-connected region IDs. Zero is background or an omitted component. |
| `regions` | Largest first, ties in row order. Each has `id` (array index + 1), bounding box `x,y,width,height`, pixel count `area`, mean pixel indices `cx,cy`, `complete` and `contours`. Each closed ring is a flat array of alternating x and y values. Collinear runs are collapsed. |
| `threshold` | Effective light/dark or alpha cutoff. −1 when unused or when the automatic split found no contrast. |

### Options and limits

Both calls take an optional plain object. Numeric options are integers.

| Option | Default and range |
| --- | --- |
| `mode` | `"light"` selects luma at or above the cutoff. `"dark"` selects below it. `"alpha"` tests alpha at or above the cutoff. `"color"` compares straight RGB. `"edges"` selects the thinned edge mask. |
| `threshold` | 0–255. Omit for an automatic Otsu split in light/dark mode or 1 in alpha mode. A uniform image has no automatic foreground. Light, dark and color exclude fully transparent pixels. |
| `color`, `tolerance` | In color mode specify `color:0xRRGGBB`. Each channel may differ by at most `tolerance` (default 24, range 0–255). |
| `edgeThreshold`, `cornerThreshold` | 48 and 24, each 1–255. Lower to include fainter features. |
| `minDistance`, `maxPoints` | 8 pixels (1–16384) and 256 corners (0–4096). |
| `minArea`, `maxRegions` | 4 pixels (1–8847360) and 64 regions (0–1024). Set `minArea:1` for single pixels. |

An input can have up to 4096×2160 pixels in total and 16384 per side.
For a custom frame supply `{width,height,pixels}` with an unshared, tightly
packed straight RGBA `Uint8Array`. Analysis is synchronous. The planes use
14 bytes per pixel including the RGBA copy, plus temporary working storage.
Set `maxPoints:0` or `maxRegions:0` to skip either geometry pass.
Each analysis can trace 65536 vertices and 4096 rings. When a region
exceeds the remaining budget its `complete` is false and its contours
are empty. The label map stays exact. Keep individual draw callbacks
within the separate drawing command limit.

## Preview a transformation loop

Copy [image-orbit.js](../scripts/image-orbit.js) beside `screenshot.png`.
Set `destination` to a second path to exchange the globe for a second
image. The show pairs edge samples by angle around the canvas center.
Choose a more specific pairing for features that must correspond exactly.
Use the same canvas and 24 fps throughout. Quote the frame list in PowerShell.

```sh
freej edit preview --show image-orbit.js --size 800 450 --fps 24 --frames "0,17,28,37,47,60,77,87,119" -o poses.png
```

Open the sheet. Check that the callouts start at real corners, the moving
edges resolve into the intended target and the first and last poses agree.
Adjust the selection and preview again before rendering the five-second loop.

```sh
freej edit render --show image-orbit.js --size 800 450 --fps 24 --duration 5 -o loop.mkv
```
