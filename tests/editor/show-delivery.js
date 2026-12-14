// A responsive title with an intentionally blank opening. The soundtrack
// fixture has transients at exactly the kick and clap cue positions below.
set_fps(30);
set_clear_all();
set_show_soundtrack("soundtrack.flac", 0, 10.4, 12.75);

const accent = new GeometryLayer(96, 64);
const hasCairo = typeof VectorLayer !== "undefined";
const lettering = hasCairo ? new VectorLayer(224, 96) : new GeometryLayer(224, 96);
for (const layer of [lettering, accent]) {
    add_layer(layer);
    layer.set_blit("SRCALPHA");
}
const x = Math.floor(get_width() / 2);
const y = Math.floor(get_height() / 2);
lettering.set_position(x - 112, y - 48);
accent.set_position(x + 54, y - 32);
if (list_filters().includes("Invert0r")) accent.add_filter(new Filter("Invert0r"));
let seal;
if (typeof SVGLayer !== "undefined") {
    seal = new SVGLayer(72, 72);
    seal.loadSVG('<svg xmlns="http://www.w3.org/2000/svg" width="72" height="72" viewBox="0 0 72 72">' +
        '<circle cx="36" cy="36" r="30" fill="#287c9a" fill-opacity="0.6"/>' +
        '<path d="M17 37L31 50L55 22" fill="none" stroke="#f4eee0" stroke-width="5"/></svg>');
    add_layer(seal);
    seal.set_blit("SRCALPHA");
    seal.set_position(x - 160, y - 36);
    seal.deactivate();
}


on_show_frame(() => {
    const {frame, num, den, seconds} = show_time();
    if (frame !== num || den !== 30 || seconds !== frame / 30)
        throw Error("show clock is off the 30 fps grid");
    if (frame === 0) return;
    if (frame === 1) {
        lettering.start();
        accent.start();
        if (seal) seal.start();
    }

    lettering.draw(g => {
        if (hasCairo) g.clear();
        else g.clear(0x00000000);
        for (let i = 0; i < 5; i++) {
            const points = [[6 + 43 * i, 80], [24 + 43 * i, 16], [40 + 43 * i, 80]];
            if (hasCairo) {
                g.beginPath();
                g.moveTo(...points[0]);
                g.lineTo(...points[1]);
                g.lineTo(...points[2]);
                g.setLineWidth(4);
                g.stroke(182, 232, 241, 255);
            } else {
                g.polyline(points, 0xb6e8f1ff);
            }
        }
    });
    const kick = frame >= 30 && frame < 34;
    const clap = frame >= 60 && frame < 63;
    accent.draw(g => g.clear(kick ? 0xf45c3980 : clap ? 0xffc15bc0 : 0x54a68340));
});
