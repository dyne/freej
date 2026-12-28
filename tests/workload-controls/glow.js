// Layered translucent strokes, independently from mask blur.
const base = new ImageLayer('base.png'); add_layer(base); base.start();
const source = new VectorLayer(W,H);
add_layer(source); source.set_blit('SRCALPHA'); source.start();
for (let i=0; i<samples; ++i) {
  source.draw(g=>{g.clear();
    for(let width of [24,12,6,2]) {g.setLineWidth(width); g.color(0x40c0f030);
      g.beginPath(); g.moveTo(W/4,H/2); g.lineTo(W/2,H/3); g.lineTo(3*W/4,H/2); g.stroke();}});
  run(0);
}
