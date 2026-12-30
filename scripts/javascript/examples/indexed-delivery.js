// Run from the installed JavaScript directory. See doc/native-profiles.md.
include("lib/picture.js");

const deliveryScreen = new Screen();
const deliveryWidth = get_width(), deliveryHeight = get_height();
const deliverySource = Picture.native("native:source", [],
    {width: deliveryWidth, height: deliveryHeight, seed: 0xff102030});
const deliveryGrade = Picture.native("native:brightness", [deliverySource], {amount: 0.125});

set_clear_all();
on_show_frame(() => deliveryGrade.render(deliveryScreen, show_time().seconds));
