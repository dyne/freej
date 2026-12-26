// From the JavaScript directory: freej --gpu off -c -s 17x9 -j examples/native-picture.js
include("lib/picture.js");
var source = Picture.native("native:source", [], {width:17, height:9, seed:0xff102030});
var grade = Picture.native("native:brightness", [source], {amount:0.1});
var frame = grade.sample({frame:12, cadence:{num:25, den:1}});
echo(JSON.stringify(frame));
grade.dispose(); source.dispose();
quit();
