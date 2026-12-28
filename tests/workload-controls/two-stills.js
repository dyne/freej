const base = new ImageLayer('base.png'), overlay = new ImageLayer('overlay.png');
add_layer(base); base.start(); add_layer(overlay); overlay.start();
overlay.place({x:0,y:0,width:W,height:H,opacity:0.5});
for (let i=0; i<samples; ++i) run(0);
