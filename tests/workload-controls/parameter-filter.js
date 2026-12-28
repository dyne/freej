const base = new ImageLayer('base.png'), effect = new Filter(brightnessId);
add_layer(base); base.start(); base.add_filter(effect);
for (let i=0; i<samples; ++i) {effect.set_parameter(1,0.25+i/4); run(0);}
