const base = new ImageLayer('base.png');
add_layer(base); base.start();
base.place({x:W/4,y:H/4,width:W/2,height:H/2,opacity:1});
for (let i=0; i<samples; ++i) run(0);
