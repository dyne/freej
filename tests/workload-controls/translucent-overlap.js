const base = new ImageLayer('base.png'); add_layer(base); base.start();
const source = new VectorLayer(W,H);
add_layer(source); source.set_blit('SRCALPHA'); source.start();
for (let i=0; i<samples; ++i) {
  source.draw(g=>{g.clear(); g.color(0xe0304080); g.fillRect(W/8,H/8,W/2,3*H/4);
    g.color(0x30e06080); g.fillRect(3*W/8,H/4,W/2,H/2);});
  run(0);
}
