// The packaged worker owns the real context. Wrap only its driver calls.
export async function exerciseSvgRetention(url, motion) {
  const workerURL = new URL(url, location.href)
  const bootstrap = URL.createObjectURL(new Blob([`
    import ${JSON.stringify(workerURL.href)};
    const gl = WebGL2RenderingContext.prototype;
    const calls = { uploads: 0, draws: 0, reads: 0, created: 0, deleted: 0 };
    let active;
    for (const [method, key] of Object.entries({
      texSubImage2D: 'uploads', drawArrays: 'draws', readPixels: 'reads',
      createTexture: 'created', deleteTexture: 'deleted'
    })) {
      const call = gl[method];
      gl[method] = function (...args) { active = this; calls[key]++; return call.apply(this, args); };
    }
    const send = self.postMessage.bind(self);
    self.postMessage = (data, ...args) => send({ ...data, calls }, ...args);
    let extension;
    self.addEventListener('message', ({ data }) => {
      if (data.type === 'svg-lose') {
        extension = active.getExtension('WEBGL_lose_context');
        active.canvas.addEventListener('webglcontextlost', () => send({ type: 'lost' }), { once: true });
        extension.loseContext();
      } else if (data.type === 'svg-restore') {
        active.canvas.addEventListener('webglcontextrestored', () => send({ type: 'restored' }), { once: true });
        extension.restoreContext();
      }
    });
  `], { type: 'text/javascript' }))
  const source = `
    const xml = '<svg width="8" height="8"><g id="ink" fill="#204060"><rect width="8" height="8"/></g></svg>';
    const first = new SvgAsset(xml), distinct = new SvgAsset(xml);
    function scene(frame, time) {
      if (time === 3) first.byId('ink').setFill('#e06020');
      const asset = time === 2 || time === 4 ? distinct : first;
      return frame.over(frame.svg(asset), frame.svg(asset));
    }
  `

  async function run(width, height, holds, placements) {
    const worker = new Worker(bootstrap, { type: 'module' })
    const context = new OffscreenCanvas(width, height).getContext('2d')
    const asRequest = (request, expected) => new Promise((resolve, reject) => {
      const timer = setTimeout(() => reject(Error('SVG worker timed out on ' + expected)), 5000)
      worker.onmessage = ({ data }) => {
        clearTimeout(timer)
        if (data.type !== expected) reject(Error(data.message ?? 'Expected worker message ' + expected))
        else resolve(data)
      }
      worker.onerror = event => {
        clearTimeout(timer)
        reject(Error(event.message))
      }
      worker.postMessage(request)
    })
    try {
      const probe = await asRequest({ type: 'select-renderer', renderer: 'webgl2', width, height }, 'renderer')
      if (probe.selected !== 'webgl2') throw Error(probe.message ?? 'WebGL 2 unavailable for SVG')
      const scene = placements ? `
        const art = new SvgAsset('<svg width="8" height="8"><rect id="a" width="4" height="8" fill="#204060"/><rect id="paint" x="4" width="4" height="6" fill="#e06020"/></svg>');
        const placements = ${JSON.stringify(placements)};
        function scene(frame, time) {
          if (time === 0) {
            const edges = [[3.99999999, 2, "a"], [4, 2, "paint"], [7.99999999, 2, "paint"], [8, 2, null],
              [-1e-50, 2, null], [3.99999999, 4.99999999, "a", true], [4, 2, null, true], [2, 5, null, true]];
            for (const [x, y, expected, clipped] of edges) {
              const hit = art.hitTestPlaced(x, y, clipped ? {crop:[0, 0, 4, 5]} : {})?.id ?? null;
              if (hit !== expected) throw Error("SVG fractional pick " + x + "," + y + ": " + hit + " != " + expected);
            }
          }
          if (time === 16) art.byId('paint').setFill('#e063e0');
          return frame.svg(art, placements[time]);
        }` : source
      await asRequest({ type: 'load', source: scene, width, height, frameStats: true }, 'ready')
      const ticks = placements ? placements.map((_, i) => i) : [0, ...Array(holds).fill(1), 2, 3, 4]
      const frames = []
      const requestFrame = (index, seconds) => asRequest({
        type: 'frame', frameId: index + 1, seconds, pointerEvents: [], outputs: { display: true, ownedPixels: Boolean(placements) }
      }, 'frame')
      for (const [index, seconds] of ticks.entries()) {
        const { bitmap, pixels, counts, resources, calls, recovery } = await requestFrame(index, seconds)
        if (!bitmap || recovery) throw Error(recovery?.message ?? 'Missing SVG bitmap')
        context.clearRect(0, 0, width, height)
        try { context.drawImage(bitmap, 0, 0) } finally { bitmap.close() }
        const bytes = context.getImageData(0, 0, width, height).data
        frames.push({ seconds, pixel: Array.from(bytes.slice((height / 2 * width + width / 2) * 4,
          (height / 2 * width + width / 2) * 4 + 4)),
          counts: [counts.svg_rasters, counts.svg_unpacks, counts.upload_calls, counts.composition_passes],
          resources, calls, raw: pixels && Array.from(pixels), placements: counts.svg_placement_passes })
      }
      let loss
      if (width === 16 && !placements) {
        await asRequest({ type: 'svg-lose' }, 'lost')
        const cpu = await requestFrame(ticks.length, 4)
        const center = (height / 2 * width + width / 2) * 4
        if (cpu.bitmap || !cpu.displayPixels) throw Error('Expected loss recovery from retained SVG bytes')
        await asRequest({ type: 'svg-restore' }, 'restored')
        const gpu = await requestFrame(ticks.length + 1, 4)
        if (!gpu.bitmap || gpu.recovery) throw Error('Expected the restored context to draw the retained SVG')
        context.clearRect(0, 0, width, height)
        try { context.drawImage(gpu.bitmap, 0, 0) } finally { gpu.bitmap.close() }
        loss = { cpu: { pixel: Array.from(cpu.displayPixels.slice(center, center + 4)),
          counts: cpu.counts, recovery: cpu.recovery, resources: cpu.resources, calls: cpu.calls },
        gpu: { pixel: Array.from(context.getImageData(0, 0, width, height).data.slice(center, center + 4)),
          counts: gpu.counts, resources: gpu.resources, calls: gpu.calls } }
      }
      const closed = await asRequest({ type: 'close' }, 'closed')
      return { width, height, probe: probe.calls, frames, loss, closed: closed.resources, calls: closed.calls }
    } finally { worker.terminate() }
  }
  try { return { held: [await run(8, 8, 300), await run(16, 8, 1)], moving: await run(8, 8, 0, motion) } }
  finally { URL.revokeObjectURL(bootstrap) }
}
