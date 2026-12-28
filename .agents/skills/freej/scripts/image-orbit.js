// Change the paths here. Use a matching canvas for a pixel-for-pixel overlay.
// With a second image, edges fly to its edges instead of forming a globe.
const input = "screenshot.png";
const destination = null; // e.g. "target.png"
const fps = 24, frames = 120, tau = 2 * Math.PI;
const source = new ImageLayer(input);
const target = destination ? new ImageLayer(destination) : null;
const w = get_width(), h = get_height(), cx = w / 2, cy = h / 2;
const unit = Math.min(w, h) / 450;
const ink = new VectorLayer(w, h);
const clamp = t => Math.max(0, Math.min(1, t));
function ease(t) {
    t = clamp(t);
    return t * t * (3 - 2 * t);
}

// Use the same contain transform for pixel centers, contour vertices and RGB layers.
function read(layer) {
    const m = layer.analyze({maxPoints: 64, minDistance: Math.max(3, Math.round(layer.h / 32)),
                             maxRegions: 20, minArea: 16, edgeThreshold: 38});
    const scale = Math.min(w / m.width, h / m.height);
    const ox = (w - scale * m.width) / 2, oy = (h - scale * m.height) / 2;
    const center = (x,y) => ({x:ox + (x+0.5)*scale, y:oy + (y+0.5)*scale});
    const anchors = m.points.map(p => center(p.x,p.y));
    // Take evenly spaced samples in raster order with bounded memory.
    let count = 0;
    for (const edge of m.edges) if (edge) ++count;
    const dots = [];
    let accumulator = 0;
    for (let i=0; i<m.edges.length; ++i) {
        if (!m.edges[i]) continue;
        accumulator += Math.min(count, 3200);
        if (accumulator < count) continue;
        accumulator -= count;
        dots.push(center(i%m.width, Math.floor(i/m.width)));
    }
    const rings = [];
    let budget = 10000;
    for (const region of m.regions) {
        if (!region.complete) continue;
        const cost = region.contours.reduce((n,r) => n + r.length/2, 0);
        if (cost > budget) continue;
        budget -= cost;
        for (const r of region.contours)
            rings.push(r.map((v,i) => (i%2 ? oy : ox) + v*scale));
    }
    return {anchors, dots, rings};
}
const a = read(source), b = target && read(target);
const angle = p => Math.atan2(p.y-cy, p.x-cx);
const around = (p,q) => angle(p)-angle(q);
a.dots.sort(around);
if (b) b.dots.sort(around);

// Pair by polar order to reduce crossings. Precompute a tilted wire globe
// with latitude and longitude bands when no target screenshot is supplied.
const goal = b ? b.dots : [];
if (!b) {
    for (let j=0; j<32; ++j) for (let i=0; i<100; ++i) {
        const longitude = j < 17 ? tau*i/100 : tau*(j-17)/30;
        const latitude = j < 17 ? (j-8)*Math.PI/18 : tau*i/100;
        const x = Math.cos(latitude)*Math.sin(longitude), y = Math.sin(latitude);
        const z = Math.cos(latitude)*Math.cos(longitude);
        const v = 0.94*y - 0.34*z;
        goal.push({x:cx + (0.94*x+0.34*v)*148*unit, y:cy + (0.94*v-0.34*x)*148*unit, z:0.34*y + 0.94*z});
    }
    goal.sort(around);
}
const paths = [];
if (a.dots.length && goal.length) {
    const count = Math.max(a.dots.length,goal.length);
    for (let j=0; j<count; ++j) {
        const p = a.dots[Math.floor(j*a.dots.length/count)];
        const q = goal[Math.floor(j*goal.length/count)];
        paths.push({p,q,delay:0.18*p.x/w});
    }
}
for (const layer of [source,target,ink]) if (layer) {
    add_layer(layer);
    layer.set_blit("SRCALPHA");
    layer.start();
}
set_fps(fps);
set_clear_all();

for (let frame=0; frame<frames; ++frame) {
    // Every parameter is a function of phase. Return to the unmodified source.
    const phase = 0.5 - 0.5*Math.cos(tau*frame/(frames-1));
    const scan = ease(phase/0.26);
    const lift = ease((phase-0.16)/0.67);
    const land = b ? ease((phase-0.77)/0.22) : 0;
    const power = scan*(1-land);
    source.place({x:0,y:0,width:w,height:h,opacity:1-lift});
    if (target) target.place({x:0,y:0,width:w,height:h,opacity:land});
    const spin = 1.65*ease((phase-0.44)/0.56);
    const cos = Math.cos(spin), sin = Math.sin(spin);
    ink.draw(g => {
        g.clear();
        if (!power) return;
        g.color(4,14,26,Math.round(power*(166+89*lift)));
        g.fillRect(0,0,w,h);
        const trace = power*(1-lift);
        if (trace) {
            g.setLineWidth(Math.max(0.7,unit));
            g.color(85,242,219,Math.round(178*trace));
            g.beginPath();
            for (const ring of a.rings) {
                g.moveTo(ring[0],ring[1]);
                for (let i=2; i<ring.length; i+=2) g.lineTo(ring[i],ring[i+1]);
                g.closePath();
            }
            g.stroke();
        }
        // Curved travel from measured edges to target positions.
        for (let band=0; band<2; ++band) {
            const size = Math.max(0.8,(band ? 2.25 : 1.6)*unit);
            if (band) g.color(132,255,235,Math.round(255*power));
            else g.color(60,163,203,Math.round(195*power));
            g.beginPath();
            for (const path of paths) {
                const {p,q,delay} = path;
                const z = b ? 0 : q.z*148*unit;
                const endX = b ? q.x : cx + (q.x-cx)*cos + z*sin;
                const depth = b ? 1 : z*cos - (q.x-cx)*sin;
                if ((depth < 0 ? 0 : 1) !== band) continue;
                const t = ease((phase-0.16-delay)/0.47), bend = 1.3*t*(1-t);
                const x = p.x + (endX-p.x)*t - (q.y-p.y)*bend;
                const y = p.y + (q.y-p.y)*t + (endX-p.x)*bend;
                g.rect(x-size/2,y-size/2,size,size);
            }
            g.fill();
        }
        // Attach callouts to real corners, then rotate them into a timing ring.
        g.setLineWidth(Math.max(0.8,1.3*unit));
        g.color(255,182,89,Math.round(255*power));
        for (let j=0; j<a.anchors.length; ++j) {
            const p = a.anchors[j], theta = tau*j/a.anchors.length - Math.PI/2;
            const dx = Math.cos(theta), dy = Math.sin(theta);
            const x = p.x*(1-lift)+(cx+dx*184*unit)*lift;
            const y = p.y*(1-lift)+(cy+dy*184*unit)*lift;
            const size = (j%4 ? 1.6 : 3.2)*unit;
            g.fillRect(x-size/2,y-size/2,size,size);
            if (j%4) continue;
            const ex = x+(x<cx ? -1 : 1)*29*unit*trace + dx*12*unit*lift;
            const ey = y+(y<cy ? -1 : 1)*29*unit*trace + dy*12*unit*lift;
            g.beginPath();
            g.moveTo(x,y);
            g.lineTo(ex,ey);
            g.lineTo(ex+(x<cx ? -1 : 1)*18*unit*trace,ey);
            g.stroke();
        }
        if (!b && lift) {
            g.color(101,235,242,Math.round(180*lift));
            for (let k=0; k<4; ++k) {
                const start = k*tau/4+phase*0.65;
                g.beginPath();
                g.arc(cx,cy,176*unit,start,start+1.25);
                g.stroke();
            }
        }
    });
    run();
}
quit();
