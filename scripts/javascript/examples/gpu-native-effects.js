// Run from the installed JavaScript directory. See doc/native-profiles.md.
include("lib/picture.js");
const screen = new Screen();
const source = Picture.native("native:source", [], {width:80, height:60, seed:0xff102030});
const grade = Picture.native("native:brightness", [source], {amount:0.1});
set_clear_all();
set_fps(24);
for (let frame=0; frame<24; ++frame) {
    grade.render(screen, {frame:frame, cadence:{num:24, den:1}});
    run();
}
echo("Native effects show: " + JSON.stringify(picture_trace()));
grade.dispose();
source.dispose();
quit();
