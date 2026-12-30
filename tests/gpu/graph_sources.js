function publish(layer, color, expected) {
    layer.start();
    layer.draw(g => { g.clear(0); g.color(color); g.fillRect(0, 0, 32, 16); });
    const deadline = Date.now() + 3000;
    for (;;) {
        try {
            if (picture_sample(layer, 0).pixels.every(pixel => (pixel >>> 0) === expected)) break;
        } catch (error) {
            if (!String(error).includes("no published frame")) throw error;
        }
        if (Date.now() >= deadline) throw Error("source generation did not publish");
        run(0);
    }
    layer.stop();
}

function grade(input) {
    const bright = Picture.native("native:brightness", [input], { amount: 0 });
    return Picture.native("native:contrast", [bright], { amount: 1 });
}

const a = new VectorLayer(32, 16), b = new VectorLayer(32, 16);
if (!add_layer(a) || !add_layer(b)) throw Error("cannot attach retained layers");
publish(a, 0xff0000ff, 0xffff0000);
publish(b, 0x0000ffff, 0xff0000ff);
const first = grade(a), second = grade(b);
const rows = [];
function observe(node, expected) {
    const pixels = node.sample(0).pixels;
    if (pixels.length !== 512 || pixels.some(pixel => (pixel >>> 0) !== expected))
        throw Error("observed the wrong source revision");
    rows.push({ trace: picture_trace(), pixel: pixels[0] >>> 0 });
}
for (const node of [first, first, second, second, first, first, second, second])
    observe(node, node === first ? 0xffff0000 : 0xff0000ff);
publish(a, 0x00ff00ff, 0xff00ff00);
observe(first, 0xff00ff00);
observe(first, 0xff00ff00);
observe(second, 0xff0000ff);
echo("SOURCES:" + JSON.stringify(rows));
quit();
