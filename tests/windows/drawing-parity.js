var layer = new VectorLayer(13, 11);
function pixels() {
    var image = layer.rgba("straight");
    if (image.width !== 13 || image.height !== 11 || image.stride !== 52 || image.alpha !== "straight")
        throw Error("snapshot metadata");
    return Array.from(image.pixels).join();
}
function rejects(fn, reason) {
    try { fn(); } catch (e) { if (!reason || e === reason) return; throw e; }
    throw Error("expected rejection");
}
layer.draw(g => {
    g.clear(0x314159ff);
    g.set_color(160, 255);
    g.fillRect(1, 2, 4, 5);
    g.setLineDash([2, 1], 0);
    g.setLineCap("round");
    g.stroke(g.path().moveTo(0, 0).lineTo(12, 10));
});
var original = pixels(), reason = {};
echo(Object.keys(layer.rgba("straight")).join());
echo("PIXELS " + original);
rejects(() => layer.draw(g => { g.clear(0); return {then(){}}; }));
rejects(() => layer.draw(g => {
    g.clear(0);
    return {get then() {
        rejects(() => g.clear(0));
        rejects(() => layer.draw(h => h.clear(0)));
        throw reason;
    }};
}), reason);
rejects(() => layer.draw(g => { g.clear(0); rejects(() => g.setLineDash([1,,2])); }));
if (pixels() !== original) throw Error("failed draw changed pixels");
layer.draw(g => g.clear(0x7137e57f));
var associated = layer.rgba("premultiplied");
if (associated.alpha !== "premultiplied" || associated.pixels.slice(0, 4).join() !== "56,27,114,127")
    throw Error("premultiplied snapshot");
// Both the measured and one-shot forms use the scalar path geometry.
const xy = [0, 0, 3.5, 9, 3.5, 9, 12, 4];
const scalar = layer.path().moveTo(0, 0).lineTo(3.5, 9).lineTo(3.5, 9).lineTo(12, 4);
function render(points) {
    layer.draw(g => {
        g.clear(0);
        g.translate(0.25, 0.5);
        g.setLineDash([2, 1]);
        g.stroke(points, {end: 0.8, offset: [0, 1], color: 0xfeed5580});
    });
    return pixels();
}
const expected = render(scalar);
for (const points of [xy, new Float32Array(xy), new Float64Array([99, ...xy]).subarray(1)]) {
    const path = layer.path(points);
    if (path.length() !== scalar.length() || path.pointAt(.6).join() !== scalar.pointAt(.6).join())
        throw Error("batch measurement");
    if (render(points) !== expected || render(path) !== expected ||
        render(path.trim(.1, .9)) !== render(scalar.trim(.1, .9)))
        throw Error("batch stroke");
    layer.draw(g => g.stroke(g.path(points).lineTo(2, 3).closePath()));
}
const buffer = new Float64Array(xy);
const retained = layer.path(buffer);
buffer.fill(0);
if (render(retained) !== expected) throw Error("path borrowed its input");
for (const bad of [[], [1, 2], [1, 2, 3], [0, 0, , 1], [0, 0, NaN, 1],
                   [0, 0, "4", 1], new Float32Array([1, 2, Infinity, 4]),
                   new Float64Array([0, 0, -32769, 1]), new Float32Array(131076)]) {
    rejects(() => layer.path(bad));
    rejects(() => layer.draw(g => { g.clear(0); g.stroke(bad); }));
}
if (pixels() !== expected) throw Error("invalid batch modified the canvas");
echo("PASS");
quit();
