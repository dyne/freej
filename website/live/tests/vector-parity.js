// Executed by the Linux, Windows and WASI bindings. Check every pixel against
// an independent oracle so a shared rendering mistake cannot pass by agreement.
function paintParity(g) {
    g.clear(0x102030ff);
    g.save();
    g.translate(2, 1);
    g.setLineDash([2, 1], 0);
    g.setLineCap("round");
    g.color(0xff8000ff);
    g.fillRect(0, 0, 4, 6);
    g.restore();
}
function verifyParity(pixels) {
    if (pixels.length !== 8 * 8 * 4) throw Error("wrong vector frame size");
    for (let y = 0; y < 8; ++y) {
        for (let x = 0; x < 8; ++x) {
            const rgba = x >= 2 && x < 6 && y >= 1 && y < 7 ? [255, 128, 0, 255] : [16, 32, 48, 255];
            for (let k = 0; k < 4; ++k)
                if (pixels[(y * 8 + x) * 4 + k] !== rgba[k]) throw Error("wrong channel at " + [x, y, k]);
        }
    }
}
