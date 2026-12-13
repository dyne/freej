// Same default -j show on Linux and Windows. run(0) is one native frame.
// Hold each logical sample for three native ticks so threaded feeds publish
// its filter state before the stable checkpoint. Native cadence is 25 fps.
var base = new MovieLayer("base é.mkv");
var second = new MovieLayer("second 日本.mkv");
var overlay = new ImageLayer("overlay é.png");
add_layer(base); add_layer(second); add_layer(overlay);
base.set_blit("SDL"); second.set_blit("SDL"); overlay.set_blit("SRCALPHA");
base.start(); second.start(); overlay.start();
var effect = new Filter("brightness");
second.add_filter(effect);
var width=base.w,height=base.h;
second.place({x:0,y:0,width:width,height:height,opacity:0});
overlay.place({x:0,y:0,width:width,height:height,opacity:0});
// Allow native Linux feed workers to publish their first source frames.
for (var warmup=0; warmup<8; ++warmup) run(0);
gc();
for (var frame=0; frame<100; ++frame) {
  // Fifty samples at three 25-fps ticks each make a six-second fade.
  var opacity=Math.min(1,frame/50);
  second.place({x:0,y:0,width:width,height:height,opacity:opacity});
  // Exact binary steps keep the pinned integer brightness LUT reproducible.
  effect.set_parameter(1,0.25+Math.min(frame,64)/128);
  if(frame==75) overlay.place({x:0,y:0,width:width,height:height,opacity:1});
  run(0); run(0); run(0);
}
quit();
