const base = new ImageLayer('base.png'); add_layer(base); base.start();
const source = new VectorLayer(W,H);
add_layer(source); source.set_blit('SRCALPHA'); source.start();
for (let i=0; i<samples; ++i) {
  source.draw(g=>{g.clear(); g.beginGroup(); g.color(0x50c0f0ff); g.fillRect(0,0,W,H);
    g.beginMask(); g.color(0xffffffff); g.fillRect(W/4,H/4,W/2,H/2);
    g.blurMask(6); g.endMask(); g.endGroup();});
  run(0);
}
