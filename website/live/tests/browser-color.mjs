// Use the same input footprints and ordering as the native gpu-color test so
// its logical bytes can be compared directly to the captured WebGL bytes.
export async function exerciseIntegerColor(moduleURL, channelURL, thresholdURL, retainRaw) {
  const { createWebglCompositor } = await import(moduleURL)
  const channelControl = await import(channelURL)
  const thresholdControl = await import(thresholdURL)
  const gl = new OffscreenCanvas(2, 2).getContext('webgl2')
  if (!gl) throw Error('Color fixtures require WebGL 2')
  const brightness = [-1, -0.5, -0.5 / 255, 0.5 / 255, 0, 0.12345, 0.5, 0.75, 1]
  const scale = [0, 0.5 / 256, 0.5, 255.5 / 256, 1, 1.0001, 1.5, 1.75, 2]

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
      let a = [0, 127, 255][y]
      const at = (y * width + x) * 4
      source.set([rgb[2], rgb[1], rgb[0], a], at)
      let channels = rgb
      if (mode === 3) {
        const distance = Math.max(...rgb.map((value, i) => Math.abs(value - key[i])))
        const outside = Math.max(0, distance - threshold)
        const coverage = outside === 0 ? 0 : softness === 0 ? 255 : Math.min(255, Math.round(outside * 255 / softness))
        a = Math.round(a * coverage / 255)
      } else {
        const luma = Math.round((77 * rgb[0] + 150 * rgb[1] + 29 * rgb[2]) / 256)
        const pivot = mode === 1 ? 128 : luma
        channels = rgb.map(value => Math.max(0, Math.min(255,
          mode === 0 ? value + amount : pivot + Math.round((value - pivot) * amount / 256))))
      }
      oracle.set([...channels, a], at)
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
  return { captures, controls }
}
