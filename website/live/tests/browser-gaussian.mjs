export async function exerciseWorkerSpatial(playerURL, install, renderer, source, fixtures, options = {}) {
  const { openWorker, dispose } = install(playerURL)
  const gpu = renderer === 'webgl2'
  const { extents = [[8, 8], [8, 24], [24, 8], [1024, 8]],
    displayFixture = { fixture: 'corner', radius: 5 }, holdFence = true } = options
  const results = []
  async function run(width, height, use) {
    const worker = openWorker({ allowReadback: true })
    let id = 0
    const receive = (type, frameId) => new Promise((resolve, reject) => {
      function stop() {
        clearTimeout(timer)
        worker.removeEventListener('message', onMessage)
        worker.removeEventListener('error', onError)
      }
      function onMessage({ data }) {
        if ((data.type === type || data.type === 'error') &&
            (frameId === undefined || frameId === data.frameId)) {
          stop()
          resolve(data)
        }
      }
      function onError(event) { stop(); reject(Error(event.message)) }
      const timer = setTimeout(() => {
        stop()
        reject(Error('Spatial worker timed out waiting for ' + type))
      }, 10000)
      worker.addEventListener('message', onMessage)
      worker.addEventListener('error', onError)
    })
    async function request(data, type) {
      const reply = receive(type, data.frameId)
      worker.postMessage(data)
      const result = await reply
      if (result.type !== type) throw Error(result.message)
      return result
    }
    const arm = fault => request({ type: 'test-arm', fault }, 'test-armed')
    async function frame(fixture, ownedPixels) {
      const reply = await request({ type: 'frame', frameId: ++id, seconds: 0,
        pointerEvents: [{ ...fixture, frameId: id }], outputs: { display: true, ownedPixels } }, 'frame')
      const bitmap = Boolean(reply.bitmap)
      reply.bitmap?.close()
      return { bitmap, counts: reply.counts, actual: reply.test, resources: reply.resources, recovery: reply.recovery,
        rgba: ownedPixels ? new Uint8Array(reply.pixels.buffer).toBase64() : undefined }
    }
    try {
      if (gpu) {
        const reply = await request({ type: 'select-renderer', renderer, width, height }, 'renderer')
        if (reply.selected !== renderer) throw Error('Spatial WebGL selection failed')
      }
      await request({ type: 'load', source, width, height, frameStats: true }, 'ready')
      const results = await use(frame, arm, receive, () => request({ type: 'test-drain' }, 'test-drained'))
      await request({ type: 'close' }, 'closed')
      return results
    } finally { worker.terminate() }
  }
  try {
    for (const [width, height] of extents) {
      await run(width, height, async (frame, arm, receive, drain) => {
        const captures = []
        for (const fixture of fixtures) captures.push(await frame(fixture, true))
        const display = await frame(displayFixture, false)
        let held, drained, restored
        if (holdFence && gpu && results.length === 0) {
          await arm('hold-fence')
          const heldFence = receive('test-fence-held')
          const pending = frame(displayFixture, true)
          await heldFence
          await arm('fence-timeout')
          held = await pending
          await arm('drain-hold')
          drained = await frame(displayFixture, true)
          await arm(null)
          await drain()
          restored = await frame(displayFixture, true)
        }
        results.push({ width, height, captures, display, held, drained, restored })
      })
    }
    return results
  } finally { dispose() }
}

export async function exerciseGaussianBudget(url, mutatedURL, weights) {
  const { createWebglCompositor, planComposition } = await import(url)
  const { createWebglCompositor: createMutated } = await import(mutatedURL)
  const width = 8, height = 8, bytes = width * height * 4
  const graph = { width, height, output: 2, nodes: [{ kind: 'source' },
    { kind: 'gaussian', source: 1, radius: 5, weights }] }
  const input = new Uint8Array(bytes)
  input.set([129, 15, 240, 255])
  function run(factory, budget) {
    const canvas = new OffscreenCanvas(width, height)
    const gl = canvas.getContext('webgl2')
    if (!gl) throw Error('Gaussian fixture requires WebGL 2')
    const compositor = factory(gl, budget)
    try {
      compositor.resize(width, height)
      const counts = { spatial_passes: 0, draw_passes: 0, upload_calls: 0, upload_bytes: 0,
        download_calls: 0, download_bytes: 0, texture_bytes: 0, texture_peak_bytes: 0 }
      const texture = compositor.render(graph, () => input, counts)
      const raw = new Uint8Array(bytes)
      if (texture && !compositor.readRgba(texture, raw, counts))
        throw Error('Gaussian fixture requires exact integer byte readback')
      return { admitted: Boolean(texture), counts, resident: compositor.textureBytes(), rgba: raw.toBase64() }
    } finally {
      compositor.close()
      gl.getExtension('WEBGL_lose_context')?.loseContext()
    }
  }
  const plan = planComposition(graph)
  return { peak: plan.peak, passes: plan.passes, effects: plan.effectPasses,
    tooSmall: run(createWebglCompositor, 3 * bytes - 1), exact: run(createWebglCompositor, 3 * bytes),
    mutated: run(createMutated, 3 * bytes) }
}

export async function exerciseConvolutionControl(url, mutatedURL, width, height, rgba, kernel) {
  const { createWebglCompositor } = await import(url)
  const { createWebglCompositor: createMutated } = await import(mutatedURL)
  const graph = { width, height, output: 2, nodes: [{ kind: 'source' },
    { kind: 'convolution', source: 1, bias: kernel.bias, weights: kernel.weights }] }
  const bgra = Uint8Array.from(rgba)
  for (let i = 0; i < bgra.length; i += 4) [bgra[i], bgra[i + 2]] = [bgra[i + 2], bgra[i]]
  function run(factory) {
    const canvas = new OffscreenCanvas(width, height)
    const gl = canvas.getContext('webgl2')
    if (!gl) throw Error('Convolution fixture requires WebGL 2')
    const compositor = factory(gl, 2 * rgba.length)
    try {
      compositor.resize(width, height)
      const counts = { spatial_passes: 0, draw_passes: 0, upload_calls: 0, upload_bytes: 0,
        download_calls: 0, download_bytes: 0, texture_bytes: 0, texture_peak_bytes: 0 }
      const texture = compositor.render(graph, () => bgra, counts)
      const raw = new Uint8Array(bgra.length)
      if (!texture || !compositor.readRgba(texture, raw, counts))
        throw Error('Convolution fixture needs exact integer readback')
      return { rgba: raw.toBase64(), counts }
    } finally {
      compositor.close()
      gl.getExtension('WEBGL_lose_context')?.loseContext()
    }
  }
  return { normal: run(createWebglCompositor), reversed: run(createMutated) }
}

export async function exerciseGlowControls(url, mutatedURL, width, height, rgba, glow) {
  const { createWebglCompositor, planComposition } = await import(url)
  const { createWebglCompositor: createMutated } = await import(mutatedURL)
  const graph = { width, height, output: 2, nodes: [{ kind: 'source' }, { kind: 'glow', source: 1, ...glow }] }
  const bgra = Uint8Array.from(rgba)
  for (let i = 0; i < bgra.length; i += 4) [bgra[i], bgra[i + 2]] = [bgra[i + 2], bgra[i]]
  function run(factory, budget) {
    const canvas = new OffscreenCanvas(width, height)
    const gl = canvas.getContext('webgl2')
    if (!gl) throw Error('Glow fixture requires WebGL 2')
    const compositor = factory(gl, budget)
    try {
      compositor.resize(width, height)
      const counts = { spatial_passes: 0, draw_passes: 0, upload_calls: 0, upload_bytes: 0,
        download_calls: 0, download_bytes: 0, texture_bytes: 0, texture_peak_bytes: 0 }
      const texture = compositor.render(graph, () => bgra, counts)
      const raw = new Uint8Array(bgra.length)
      if (texture && !compositor.readRgba(texture, raw, counts))
        throw Error('Glow fixture needs exact integer readback')
      return { admitted: Boolean(texture), rgba: raw.toBase64(), counts, bytes: compositor.textureBytes() }
    } finally {
      compositor.close()
      gl.getExtension('WEBGL_lose_context')?.loseContext()
    }
  }
  const plan = planComposition(graph)
  const budget = 3 * bgra.length
  return { peak: plan.peak, passes: plan.passes, effects: plan.effectPasses,
    below: run(createWebglCompositor, budget - 1), normal: run(createWebglCompositor, budget),
    altered: run(createMutated, budget) }
}
