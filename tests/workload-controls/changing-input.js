// A mutable source with the same Sobel; raster work is explicitly additional.
const base = new ImageLayer('base.png'); add_layer(base); base.start();
const source = new VectorLayer(W,H);
add_layer(source); source.set_blit('SRCALPHA'); source.start();
source.add_filter(new Filter(sobelId));
for (let i=0; i<samples; ++i) {
  source.draw(g=>{g.clear(0x204060ff); g.color(0xe07030ff);
    g.fillRect(W/8+i*W/4,H/4,W/8,H/2);});
  run(0);
}
