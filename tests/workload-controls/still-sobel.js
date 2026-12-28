const base = new ImageLayer('base.png');
add_layer(base); base.start(); base.add_filter(new Filter(sobelId));
for (let i=0; i<samples; ++i) run(0);
