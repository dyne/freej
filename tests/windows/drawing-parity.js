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
echo("PASS");
quit();
