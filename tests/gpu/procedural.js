// Native counterpart to the packaged browser scene at the graph test extent.
const width = 32, height = 16;
const ticks = [[0, false], [.25, false], [.25, false], [1.25, false],
    [1.75, true], [1.875, false], [.125, false], [0, true], [.375, true]];
const checker = Picture.native("native:source", [], {width, height, seed: 0xff011548});
const solid = Picture.native("native:solid", [], {width, height, color: 0x15213cff});
const overlay = new VectorLayer(width, height);
if (!add_layer(overlay)) throw Error("attach procedural foreground");
const output = new Screen();
const rows = [];
let raster = false;
let controls = 0;
const phase = time => { controls++; return time - Math.floor(time); };
const forward = Picture.native("native:crossfade", [checker, solid], {progress:phase});
const backward = Picture.native("native:crossfade", [solid, checker], {progress:phase});
for (const [seconds, toggle] of ticks) {
    if (toggle) raster = !raster;
    const fade = Math.floor(seconds) % 2 ? backward : forward;
    const graded = Picture.native("native:brightness", [fade], {amount:20 / 255});
    // Both layers are opaque. This Q16 weight rounds identically to byte
    // source-over with opacity 64/255 for every pair of channel values.
    const background = Picture.native("native:crossfade", [solid, graded], {progress:16448 / 65536});
    let scene = background;
    if (raster) {
        overlay.start();
        const x = Math.floor(seconds * 48) % 27;
        overlay.draw(g => {
            g.clear(0);
            g.color(0xffc971ff); g.fillRect(x, 8, 6, 2);
            g.color(0x5ef2d4ff); g.fillRect(x + 2, 6, 2, 6);
        });
        const {pixels: rgba} = overlay.rgba("straight");
        const expected = Uint32Array.from({length: width * height}, (_, i) =>
            ((rgba[i * 4 + 3] << 24) | (rgba[i * 4] << 16) | (rgba[i * 4 + 1] << 8) | rgba[i * 4 + 2]) >>> 0);
        const deadline = Date.now() + 3000;
        // Wait for this exact CPU revision to publish before measuring the
        // graph. The layer thread may still be publishing the previous frame.
        while (true) {
            try {
                if (picture_sample(overlay, 0).pixels.every((pixel, i) => pixel >>> 0 === expected[i])) break;
            } catch (error) {
                if (!String(error).includes("no published frame")) throw error;
            }
            if (Date.now() >= deadline) throw Error("procedural foreground did not publish");
            run(0);
        }
        overlay.stop();
        // The opaque foreground is also a mask. At the selected threshold
        // transparent black chooses the background and ink retains itself.
        scene = Picture.native("native:luma-matte", [overlay, background, overlay], {progress:1 / 256});
    }
    const count = controls;
    scene.render(output, seconds);
    if (controls !== count + 1) throw Error("procedural render evaluated its clock twice");
    const render = picture_trace();
    const {pixels} = scene.sample(seconds);
    if (controls !== count + 2) throw Error("procedural sample evaluated its clock twice");
    rows.push({seconds, raster, render, sample: picture_trace(), pixels});
}
echo("PROCEDURAL:" + JSON.stringify(rows));
quit();
