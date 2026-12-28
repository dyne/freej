const base = new ImageLayer('base.png'); add_layer(base); base.start();
const source = new VectorLayer(W,H);
add_layer(source); source.set_blit('SRCALPHA'); source.start();
for (let i=0; i<samples; ++i) {
  source.draw(g=>{g.clear(); g.color(0xffffffff); g.setLineWidth(0.25);
    for(let p=0;p<100;++p) {g.beginPath(); g.moveTo(W/2+p*2,H/2+0.25);
      g.lineTo(W/2+p*2+0.75,H/2+1.25); g.stroke();}});
  run(0);
}
