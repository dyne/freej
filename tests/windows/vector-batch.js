// SPDX-License-Identifier: GPL-3.0-or-later
// Run with freej -j vector-batch.js. Isolate submission from Cairo and pacing.
const layer = new VectorLayer(128, 128);
const xy = new Float64Array(129 * 2);
for (let i = 0; i <= 128; ++i) {
    xy[2 * i] = i;
    xy[2 * i + 1] = 60 + 35 * Math.sin(i / 8);
}
function scalar() {
    const path = layer.path().moveTo(xy[0], xy[1]);
    for (let i = 2; i < xy.length; i += 2) path.lineTo(xy[i], xy[i + 1]);
    return path;
}
function batch() { return layer.path(xy); }
function measure(build, count) {
    const start = Date.now();
    let length = 0;
    for (let i = 0; i < count; ++i) length += build().length();
    return {ms: Date.now() - start, length};
}
measure(scalar, 200);
measure(batch, 200);
const count = 40 * 300;
const reference = scalar().length();
for (const build of [scalar, batch, batch, scalar]) {
    const result = measure(build, count);
    if (Math.abs(result.length / count - reference) > 1e-8) throw Error("length mismatch");
    echo(build.name + " " + count + " paths " + result.ms + " ms");
}
quit();
