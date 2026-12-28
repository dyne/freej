// Independent native-size still control. W, H and samples are fixture inputs.
const base = new ImageLayer('base.png');
add_layer(base); base.start();
for (let i=0; i<samples; ++i) run(0);
