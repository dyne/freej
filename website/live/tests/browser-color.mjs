// Use the same input footprints and ordering as the native gpu-color test so
// its logical bytes can be compared directly to the captured WebGL bytes.
export async function exerciseIntegerColor(moduleURL, channelURL, thresholdURL, retainRaw) {
  const { createWebglCompositor, planComposition } = await import(moduleURL)
  const channelControl = await import(channelURL)
  const thresholdControl = await import(thresholdURL)
  const gl = new OffscreenCanvas(2, 2).getContext('webgl2')
  if (!gl) throw Error('Color fixtures require WebGL 2')
  const brightness = [-1, -0.5, -0.5 / 255, 0.5 / 255, 0, 0.12345, 0.5, 0.75, 1]
  const scale = [0, 0.5 / 256, 0.5, 255.5 / 256, 1, 1.0001, 1.5, 1.75, 2]

  function colorPixel([r, g, b, a], [mode, amount, threshold, softness, ...key]) {
    const rgb = [r, g, b]
    if (mode === 3) {
      const distance = Math.max(...rgb.map((value, i) => Math.abs(value - key[i])))
      const outside = Math.max(0, distance - threshold)
      const coverage = outside === 0 ? 0 : softness === 0 ? 255 : Math.min(255, Math.round(outside * 255 / softness))
      return [...rgb, Math.round(a * coverage / 255)]
    }
    const luma = Math.round((77 * r + 150 * g + 29 * b) / 256)
    const pivot = mode === 1 ? 128 : luma
    const channels = rgb.map(value => Math.max(0, Math.min(255,
      mode === 0 ? value + amount : pivot + Math.round((value - pivot) * amount / 256))))
    return [...channels, a]
  }

  function fixture(width, mode, variant, keyId) {
    const height = 3
    const bytes = 4 * width * height
    const source = new Uint8Array(bytes), oracle = new Uint8Array(bytes)
    const key = keyId ? [51, 102, 153] : [0, 255, 0]
    const amount = mode === 3 ? 0 : Math.round(mode === 0 ? brightness[variant] * 255 : scale[variant] * 256)
    const threshold = mode === 3 ? variant % 3 * 32 : 0
    const softness = mode === 3 ? Math.floor(variant / 3) * 64 : 0
    const graph = { width, height, output: 2, nodes: [{ kind: 'source' },
      { kind: 'color', source: 1, controls: [mode, amount, threshold, softness, ...key] }] }
    for (let y = 0; y < height; ++y) for (let x = 0; x < width; ++x) {
      const rgb = y === 2 ? [51 + x % 205, 102, 153]
        : [x % 256, y === 1 ? 255 : x * 17 % 256, y === 1 ? 0 : x * 73 % 256]
      const a = [0, 127, 255][y]
      const at = (y * width + x) * 4
      source.set([rgb[2], rgb[1], rgb[0], a], at)
      oracle.set(colorPixel([...rgb, a], graph.nodes[1].controls), at)
    }
    return { graph, source, oracle }
  }

  function draw(engine, { graph, source, oracle }) {
    const counts = { draw_passes: 0, composition_passes: 0, color_passes: 0, upload_calls: 0,
      upload_bytes: 0, texture_bytes: 0, texture_peak_bytes: 0, download_calls: 0, download_bytes: 0 }
    const texture = engine.render(graph, () => source, counts)
    const actual = new Uint8Array(oracle.length)
    if (!engine.readRgba(texture, actual, counts)) throw Error('Color fixture needs exact integer attachment readback')
    const first = oracle.findIndex((expected, i) => actual[i] !== expected)
    return { bytes: actual.length, counts, mismatch: first < 0 ? null
      : { first, expected: oracle[first], actual: actual[first] }, raw: retainRaw ? actual.toBase64() : undefined }
  }

  const captures = [], controls = []
  for (const [factory, mutation] of [[createWebglCompositor, null],
    [channelControl.createWebglCompositor, 'channel-order'], [thresholdControl.createWebglCompositor, 'threshold']]) {
    const engine = factory(gl)
    try {
      if (mutation) {
        engine.resize(257, 3)
        const { raw: _raw, ...capture } = draw(engine, fixture(257, 3, 0, 1))
        controls.push({ mutation, ...capture })
        continue
      }
      for (const width of [1, 17, 257]) {
        engine.resize(width, 3)
        for (let mode = 0; mode < 4; ++mode)
          for (let variant = 0; variant < 9; ++variant)
            for (let keyId = 0; keyId < (mode === 3 ? 2 : 1); ++keyId)
              captures.push({ width, mode, variant, keyId, ...draw(engine, fixture(width, mode, variant, keyId)) })
      }
    } finally { engine.close() }
  }
  const chains = []
  for (const length of [1, 3, 8, 9]) {
    const { graph, source } = fixture(17, 0, 0, 0)
    graph.nodes.length = 1
    for (let i = 0; i < length; ++i) graph.nodes.push({ kind: 'color', source: i + 1,
      controls: [i % 3, [9, 276, 184][i % 3], 0, 0, 0, 255, 0] })
    graph.output = graph.nodes.length
    const oracle = new Uint8Array(source.length)
    for (let at = 0; at < source.length; at += 4) {
      const bgra = source.subarray(at, at + 4)
      let value = [bgra[2], bgra[1], bgra[0], bgra[3]]
      for (const { controls } of graph.nodes.slice(1)) value = colorPixel(value, controls)
      oracle.set(value, at)
    }
    const runs = []
    for (const fuseColor of [true, false]) {
      const engine = createWebglCompositor(gl)
      try {
        engine.resize(graph.width, graph.height)
        const counts = { draw_passes: 0, color_passes: 0, upload_calls: 0, upload_bytes: 0, texture_bytes: 0,
          texture_peak_bytes: 0, download_calls: 0, download_bytes: 0 }
        const plan = planComposition(graph, { fuseColor })
        const texture = engine.render(graph, () => source, counts, plan)
        const pixels = new Uint8Array(source.length)
        if (!engine.readRgba(texture, pixels, counts)) throw Error('Color chain readback failed')
        runs.push({ rgba: pixels.toBase64(), counts, planned: plan.passes })
      } finally { engine.close() }
    }
    chains.push({ length, fused: runs[0], unfused: runs[1], oracle: oracle.toBase64() })
  }
  return { captures, controls, chains }
}

export async function exerciseTexturePool(url) {
  const { createWebglCompositor } = await import(url)
  const gl = new OffscreenCanvas(8, 8).getContext('webgl2')
  if (!gl) throw Error('Texture pool fixture requires WebGL 2')
  const storage = gl.texStorage2D.bind(gl), remove = gl.deleteTexture.bind(gl), upload = gl.texSubImage2D.bind(gl)
  let observedUploads = 0
  const allocations = new Map()
  gl.texStorage2D = (target, levels, format, width, height) => {
    storage(target, levels, format, width, height)
    allocations.set(gl.getParameter(gl.TEXTURE_BINDING_2D), 4 * width * height)
  }
  gl.deleteTexture = texture => {
    remove(texture)
    allocations.delete(texture)
  }
  gl.texSubImage2D = (...args) => {
    upload(...args)
    ++observedUploads
  }
  const budget = 2 * 8 * 8 * 4
  const compositor = createWebglCompositor(gl, budget, { retainSources: true })
  const frames = [], presentation = []
  let graph, bgra
  try {
    for (let frame = 0; frame < 270; ++frame) {
      if (frame === 0 || frame === 180) {
        const extent = frame === 0 ? 8 : 4
        compositor.resize(extent, extent)
        graph = { width: extent, height: extent, output: 2, nodes: [{ kind: 'source' },
          { kind: 'color', source: 1, controls: [0, 9, 0, 0, 0, 255, 0] }] }
        bgra = Uint8Array.from({ length: extent * extent * 4 }, (_, i) =>
          i % 4 === 3 ? (i + 1) % 8 ? 0 : 139 : (i * 13 + 19) & 255)
      }
      if (frame === 90) bgra[0] ^= 32 // Same address, changed RGB under zero alpha.
      const counts = { draw_passes: 0, color_passes: 0, upload_calls: 0, upload_bytes: 0, texture_bytes: 0,
        texture_peak_bytes: 0, download_calls: 0, download_bytes: 0 }
      const before = observedUploads
      const target = compositor.render(graph, () => bgra, counts)
      const rgba = new Uint8Array(bgra.length)
      if (!compositor.readRgba(target, rgba, counts)) throw Error('Texture pool readback failed')
      for (let i = 0; i < rgba.length; i += 4) {
        if (rgba[i] !== Math.min(255, bgra[i + 2] + 9) || rgba[i + 1] !== Math.min(255, bgra[i + 1] + 9) ||
            rgba[i + 2] !== Math.min(255, bgra[i] + 9) || rgba[i + 3] !== bgra[i + 3])
          throw Error('Texture pool logical pixel mismatch at frame ' + frame)
      }
      const actual = [...allocations.values()].reduce((sum, size) => sum + size, 0)
      frames.push({ frame, counts, actual, uploads: observedUploads - before,
        rgba: [0, 90, 180, 269].includes(frame) ? rgba.toBase64() : undefined })
    }
    const rgba = new Uint8ClampedArray(bgra.length)
    for (let frame = 0; frame < 3; ++frame) {
      if (frame === 2) rgba[0] = 77
      const counts = { upload_calls: 0, upload_bytes: 0 }
      const before = observedUploads
      compositor.uploadRgba(rgba, counts)
      presentation.push({ counts, uploads: observedUploads - before })
    }
  } finally { compositor.close() }
  const tightBudget = 3 * 8 * 8 * 4
  const tight = createWebglCompositor(gl, tightBudget, { retainSources: true })
  const pressure = []
  try {
    tight.resize(8, 8)
    const graph = { width: 8, height: 8, output: 4, nodes: [{ kind: 'source' }, { kind: 'source' },
      { kind: 'over', background: 1, foreground: 2, opacity: 0 },
      { kind: 'gaussian', source: 3, radius: 1, weights: [8192, 4096, 0, 0, 0, 0, 0, 0, 0] }] }
    const colors = [[10, 22, 145, 77], [111, 32, 24, 200]].map(color =>
      Uint8Array.from({ length: 8 * 8 * 4 }, (_, i) => color[i % 4]))
    for (let frame = 0; frame < 3; ++frame) {
      const counts = { draw_passes: 0, composition_passes: 0, spatial_passes: 0, texture_bytes: 0,
        texture_peak_bytes: 0, upload_calls: 0, upload_bytes: 0, download_calls: 0, download_bytes: 0 }
      const before = observedUploads
      const texture = tight.render(graph, id => colors[id - 1], counts)
      const rgba = new Uint8Array(8 * 8 * 4)
      if (!texture || !tight.readRgba(texture, rgba, counts) ||
          rgba.some((value, i) => value !== [145, 22, 10, 77][i % 4]))
        throw Error('A tight pool changed pixels or declined a fitting graph')
      pressure.push({ counts, actual: [...allocations.values()].reduce((sum, size) => sum + size, 0),
        uploads: observedUploads - before })
    }
  } finally { tight.close() }
  return { frames, presentation, pressure, tightBudget, remaining: allocations.size, budget }
}
