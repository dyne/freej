// SPDX-License-Identifier: GPL-3.0-or-later
function outcome(call) {
    try { return String(call()); } catch (error) { return error.message; }
}

const bottom = new VectorLayer(16, 16);
const top = new VectorLayer(8, 8);
const effect = new Filter("brightness");
const image = new ImageLayer("tiny.bmp");
const imageInfo = image.analyze();
const staleLayer = Object.create(Object.getPrototypeOf(top));
const staleFilter = Object.create(Object.getPrototypeOf(effect));

const errors = {
    dimension: [top.w, top.h],
    image: [imageInfo.width, imageInfo.height],
    imageReceiver: outcome(() => image.analyze.call(top)),
    imageOptions: outcome(() => image.analyze({mode: "not-an-analysis"})),
    staleLayer: outcome(() => staleLayer.start()),
    staleFilter: outcome(() => staleFilter.set_parameter(0, 0.5)),
    missingFilter: outcome(() => top.add_filter()),
    invalidFilter: outcome(() => top.add_filter({})),
    invalidFilterId: outcome(() => top.add_filter(new Filter("binding-test-missing"))),
    filterArgs: outcome(() => effect.set_parameter(0)),
    parameterMissing: outcome(() => effect.set_parameter("binding-test-missing", 0.5)),
    setParameterArity: effect.set_parameter.length,
    positionMissing: outcome(() => top.set_position(2)),
    positionBoolean: outcome(() => top.set_position("2", true)),
    positionExtra: outcome(() => top.set_position(2, 2, 2)),
    badPlacement: outcome(() => top.place({x: 0, y: 0, width: 8, height: -1})),
    badFit: outcome(() => top.place({x: 0, y: 0, width: 8, height: 8}, "unknown")),
    badOpacity: outcome(() => top.place({x: 0, y: 0, width: 8, height: 8, opacity: 1.5})),
    unboundPlacement: outcome(() => top.place(null)),
};

bottom.draw(g => g.clear(0xff0000ff));
top.draw(g => g.clear(0x0000ffff));
if (!add_layer(bottom) || !add_layer(top)) throw Error("attach both layers");
bottom.set_blit("SRCALPHA");
top.set_blit("SRCALPHA");
top.place({x: 4, y: 4, width: 8, height: 8, opacity: 0.5}); // default contain
errors.throwingGetter = outcome(() => top.place({
    x: 0, y: 0, width: 8, height: 8,
    get opacity() { throw Error("opacity getter"); },
}));
echo("OBJECTS " + JSON.stringify(errors));

bottom.start();
top.activate();
run(0);
top.deactivate();
run(0);
top.place(null);
top.set_position(0, 0);
top.start();
run(0);
top.stop();
run(0);
quit();
