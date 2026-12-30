// Run from the installed JavaScript directory. See doc/native-profiles.md.
include("lib/picture.js");
const screen = new Screen();
const pattern = Picture.native("native:source", [], {width:80, height:64, seed:0xff183c70});
const invert = Picture.native("native:invert", [pattern], {});
const sobel = Picture.native("native:sobel", [pattern], {});
set_clear_all();
set_fps(24);
for (const [effect, node] of [["invert", invert], ["sobel", sobel]]) {
    for (let frame=0; frame<12; ++frame) {
        node.render(screen, {frame:frame, cadence:{num:24, den:1}});
        if (frame === 0) echo("Audited " + effect + ": " + JSON.stringify(picture_trace()));
        run();
    }
}
sobel.dispose();
invert.dispose();
pattern.dispose();
quit();
