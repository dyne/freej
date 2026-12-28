// A thrown assertion aborts headless preview before a sheet can be published.
function check(ok, message) {
    if (!ok) throw Error(message);
}
function rejects(f) {
    try { f(); } catch (_) { return; }
    throw Error("invalid analysis accepted");
}
const source = new ImageLayer("screenshot.png");
const a = source.analyze({minArea: 1, minDistance: 4});
const i = 16 * 64 + 40;
check(a.width === 64 && a.height === 48 && a.stride === 256, "source dimensions");
check(a.pixels instanceof Uint8Array && a.pixels.slice(i*4, i*4+4).join() === "255,202,97,255", "RGBA");
check(a.labels instanceof Uint16Array && a.gx instanceof Int16Array, "plane types");
check(a.luma[0] < a.threshold && a.luma[i] >= a.threshold, "automatic split");
check(a.contrast[i] === 245 && a.strength[i] === 245 && a.gx[i] === 980 && !a.gy[i], "Sobel");
check(a.edges[i-1] === 255 && !a.edges[i] && !a.edges[i+1], "one-pixel ridge");
check(a.points.some(p => p.x === 40 && p.y === 9), "pixel corner");
for (let k = 1; k < a.points.length; ++k) {
    const p = a.points[k];
    check(p.score <= a.points[k-1].score, "ranked corners");
    for (let j = 0; j < k; ++j)
        check(Math.hypot(p.x-a.points[j].x, p.y-a.points[j].y) >= 4, "corner separation");
}
const [outline, button, dot, last] = a.regions;
check(a.regions.length === 4 && outline.area === 304 && outline.contours.length === 2, "hole");
check(button.area === 256 && button.cx === 47.5 && button.cy === 16.5, "centroid");
check(button.x === 40 && button.y === 9 && button.width === 16 && button.height === 16, "box");
check(a.labels[i] === button.id && a.labels[16*64+9] === 0, "region lookup");
check(dot.area === 1 && last.area === 1 && last.x === 63 && last.y === 47, "diagonal border");
const again = analyze_rgba(a,{mode:"color",color:0xffca61,tolerance:0,minArea:1,minDistance:4});
check(JSON.stringify(again.regions) === JSON.stringify(a.regions), "color and luma geometry");
check(JSON.stringify(again.points) === JSON.stringify(a.points), "deterministic points");
a.pixels.fill(0);
const b = source.analyze({mode:"dark",threshold:100,maxRegions:1,maxPoints:2});
check(b.regions.length === 1 && b.points.length === 2 && b.labels[0] && !b.labels[i], "limits");
check(b.pixels[i*4] === 255, "independent snapshot");
const edges = source.analyze({mode:"edges",minArea:1,maxRegions:1024});
check(edges.labels.every((id,j) => !!id === !!edges.edges[j]), "edge selection");

const ink = new VectorLayer(64,48);
function repaint(map) {
    ink.draw(g => {
        g.clear();
        g.color(40,255,255,255);
        g.setFillRule("evenodd");
        for (const region of map.regions) {
            check(region.complete, "unexpected contour limit");
            g.beginPath();
            for (const ring of region.contours) {
                g.moveTo(ring[0],ring[1]);
                for (let j=2; j<ring.length; j+=2) g.lineTo(ring[j],ring[j+1]);
                g.closePath();
            }
            g.fill();
        }
    });
    const rgba = ink.rgba("straight");
    check(map.labels.every((id,j) => rgba.pixels[4*j+3] === (id ? 255 : 0)), "trace round trip");
    return rgba;
}
const traced = analyze_rgba(repaint(a), {mode:"alpha", minArea:1});
check(traced.labels.every((id,j) => id === a.labels[j]), "image to vector to image");
const pixels = new Uint8Array(64*48*4);
const frame = {width:64,height:48,pixels};
pixels[4*i] = 255;
const empty = analyze_rgba(frame);
check(!empty.regions.length && !empty.points.length && !empty.contrast.some(Boolean), "hidden RGB");
pixels.fill(255);
check(!analyze_rgba(frame).regions.length, "constant field");
pixels.fill(0);
pixels[3] = 127;
pixels[7] = 128;
check(analyze_rgba(frame,{mode:"alpha",threshold:128,minArea:1}).regions[0].x === 1, "alpha cutoff");

// Equal luminance, different chroma. The boundary must still be detected.
for (let j=0; j<64*48; ++j) pixels.set(j%64 < 32 ? [255,0,0,255] : [0,76,0,255],4*j);
const chroma = analyze_rgba(frame);
check(chroma.luma[0] === chroma.luma[32] && chroma.edges[31] === 255, "chromatic edge");

// Only a weak edge connected to a strong one should survive hysteresis.
for (let y=0; y<48; ++y) for (let x=0; x<64; ++x) {
    pixels.set([x<16 ? 0 : x<32 && y<20 ? 80 : x<48 ? 40 : 80, 0, 0, 255],4*(64*y+x));
}
const weak = analyze_rgba(frame,{edgeThreshold:35});
check(weak.edges[36*64+15] && weak.edges[36*64+47], "two weak ridges");
const linked = analyze_rgba(frame,{edgeThreshold:70,maxPoints:0,maxRegions:0});
check(linked.edges[36*64+15] === 255 && !linked.edges[36*64+47], "connected weak edges");
check(!linked.points.length && !linked.regions.length && !linked.labels.some(Boolean), "maps only");

// Many diagonal junctions, concavities, islands, border contacts and holes.
let seed = 127;
for (let n=0; n<4; ++n) {
    for (let j=3; j<pixels.length; j+=4) {
        seed = (Math.imul(seed,1664525) + 1013904223) >>> 0;
        pixels[j] = seed >>> 31 ? 255 : 0;
    }
    const mask = analyze_rgba(frame,{mode:"alpha",minArea:1,maxRegions:1024});
    check(mask.labels.every((id,j) => !!id === !!pixels[4*j+3]), "all components labeled");
    repaint(mask);
}
// A large perforated component keeps its labels but never yields a partial path.
const holes = new Uint8Array(144*144*4);
for (let j=0; j<144*144; ++j) holes[4*j+3] = j%2 && Math.floor(j/144)%2 ? 0 : 255;
const busy = analyze_rgba({width:144,height:144,pixels:holes},{mode:"alpha"});
check(busy.labels[0] === 1 && !busy.regions[0].complete &&
      busy.regions[0].contours.length === 0, "bounded contour fallback");

for (const options of [null, [], {mode:"x"}, {mode:"color"}, {threshold:256}, {edgeThreshold:0},
                       {maxPoints:4097}, {maxRegions:-1}, {minArea:1.5}, {minDistance:NaN},
                       {cornerThreshold:Infinity}, {unknown:1}, {get mode() {return "light";}}])
    rejects(() => source.analyze(options));
rejects(() => source.analyze.call(ink));
rejects(() => analyze_rgba(ink.rgba("premultiplied")));
rejects(() => analyze_rgba({...frame,width:0}));
rejects(() => analyze_rgba({...frame,width:4096,height:4096}));
rejects(() => analyze_rgba({...frame,stride:128}));
rejects(() => analyze_rgba({...frame,pixels:new Uint8Array(4)}));
rejects(() => analyze_rgba({...frame,alpha:"premultiplied"}));

add_layer(source);
add_layer(ink);
ink.set_blit("SRCALPHA");
source.start();
ink.start();
for (const map of [a,b]) {
    repaint(map);
    run();
}
quit();
