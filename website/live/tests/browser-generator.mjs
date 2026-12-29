// Runs against the fingerprinted production worker in the CLI browser harness.
export async function exerciseWorkerGenerators(workerURL, renderer, fixtures, source, pluginSource) {
  async function run(source, use) {
    const worker = new Worker(workerURL, {type: 'module'})
    let frameId = 0
    async function request(data, type) {
      const result = await new Promise((resolve, reject) => {
        worker.onmessage = event => resolve(event.data)
        worker.onerror = event => reject(Error(event.message))
        worker.postMessage(data)
      })
      if (result.type !== type || result.recovery)
        throw Error(JSON.stringify({type: result.type, message: result.message, recovery: result.recovery}))
      return result
    }
    try {
      if (renderer === 'webgl2') {
        const selection = await request({type: 'select-renderer', renderer, width: 16, height: 16}, 'renderer')
        if (selection.selected !== renderer) throw Error(JSON.stringify(selection))
      }
      await request({type: 'load', source, width: 16, height: 16, frameStats: true}, 'ready')
      return await use(async (seconds, pointer, ownedPixels) => {
        const display = renderer === 'webgl2' || !ownedPixels
        const result = await request({type: 'frame', frameId: ++frameId, seconds, pointerEvents: [pointer],
          outputs: {display, ownedPixels}}, 'frame')
        const bitmap = Boolean(result.bitmap)
        result.bitmap?.close()
        return {counts: result.counts, bitmap, rgba: ownedPixels
          ? new Uint8Array(result.pixels.buffer).toBase64() : undefined}
      })
    } finally { worker.terminate() }
  }

  const display = await run(source, async frame => {
    const captures = []
    for (const fixture of fixtures) captures.push(await frame(fixture.seconds, fixture, false))
    return captures
  })
  const observed = await run(source, async frame => {
    const captures = []
    for (const fixture of fixtures) captures.push(await frame(fixture.seconds, fixture, true))
    return captures
  })
  const plugin = await run(pluginSource, async frame => {
    const captures = []
    for (let call = 1; call <= 3; ++call) captures.push(await frame(0.256, {call, show: call === 2}, true))
    return captures
  })
  return {display, observed, plugin}
}
