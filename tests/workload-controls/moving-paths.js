const base = new ImageLayer('base.png'); add_layer(base); base.start();
const source = new VectorLayer(W,H);
add_layer(source); source.set_blit('SRCALPHA'); source.start();
for (let i=0; i<samples; ++i) {
  source.draw(g=>{g.clear(); g.color(0x40b0e0ff); g.setLineWidth(1.5);
    for(let p=0;p<40;++p) {g.beginPath(); g.moveTo(W/8,H*(p+1)/42);
      g.lineTo(W/2+i*W/16,H*(p+1)/42+H/16); g.lineTo(7*W/8,H*(p+1)/42); g.stroke();}});
  run(0);
}
