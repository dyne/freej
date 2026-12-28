const base = new ImageLayer('base.png'); add_layer(base); base.start();
const source = new VectorLayer(W,H);
add_layer(source); source.set_blit('SRCALPHA'); source.start();
for (let i=0; i<samples; ++i) {
  source.draw(g=>{g.clear(); g.beginLinearGradient(0,0,W,H);
    g.addGradientStop(0,0xf02030ff); g.addGradientStop(0.4,0x20d08080);
    g.addGradientStop(1,0x3040e0ff); g.useGradient(); g.fillRect(0,0,W,H);});
  run(0);
}
