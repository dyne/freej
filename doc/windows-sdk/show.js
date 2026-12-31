// SPDX-License-Identifier: GPL-3.0-or-later
const layer = new VectorLayer(320, 192);
add_layer(layer);
layer.start();
set_fps(25);
for (let i = 0; i < 100; ++i) {
    layer.draw(g => {
        g.clear(0x101828ff);
        g.color(0x20b0a0ff);
        g.fillRect(i * 3, 80, 20, 32);
    });
    run(0);
}
