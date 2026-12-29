export async function exerciseObservation(playerURL, install) {
  const { openWorker, dispose } = install(playerURL)
  const gpu = openWorker({ allowReadback: true })
  const cpu = openWorker()
  const noByteReadback = openWorker({ rejectByteReadback: true })
  function request(worker, data) {
    return new Promise((resolve, reject) => {
      worker.onmessage = ({ data: result }) => {
        if (result.type.startsWith('test-') && result.type !== 'test-armed') return
        if (result.type === 'error') reject(Error(result.message))
        else resolve(result)
      }
      worker.onerror = event => reject(Error(event.message))
      worker.postMessage(data)
    })
  }
  const source = `
    let evaluations = 0;
    function scene(frame, seconds) {
      const step = Math.round(seconds * 30);
      if (++evaluations !== step) throw Error("wrong evaluation count");
      const base = frame.vector(g => {
        g.clear(0);
        g.color(0x9a5837ff); g.fillRect(0, 0, 2, 1);
        g.color(0x3680c8ff); g.fillRect(5, 6, 3, 2);
      });
      const layer = frame.vector(g => {
        g.clear(0);
        g.color(0xd52a7681); g.fillRect(2, 1, 4, step);
      });
      let output = frame.over(base, layer, 0.499999999);
      if (step < 4) output = frame.over(output, layer, 0.75);
      return output;
    }
  `
  const outputModes = [[true, false], [false, true], [true, true], [true, true], [true, true]]
  try {
    const selection = { type: 'select-renderer', renderer: 'webgl2', width: 8, height: 8 }
    for (const worker of [gpu, noByteReadback]) {
      const { selected, message } = await request(worker, selection)
      if (selected !== 'webgl2') throw Error(message)
    }
    await Promise.all([gpu, cpu, noByteReadback].map(worker => request(worker, {
      type: 'load', source, width: 8, height: 8, frameStats: true
    })))
    const captures = []
    let first
    for (const [index, [display, ownedPixels]] of outputModes.entries()) {
      const frameId = index + 1
      if (frameId === 5) await request(gpu, { type: 'test-arm', fault: 'before-publication' })
      const message = { type: 'frame', frameId, seconds: frameId / 30 }
      const [observed, expected] = await Promise.all([
        request(gpu, { ...message, outputs: { display, ownedPixels } }),
        request(cpu, { ...message, outputs: { display: true, ownedPixels: true } })
      ])
      try {
        const bytes = observed.pixels && [...observed.pixels]
        const preview = observed.displayPixels && [...observed.displayPixels]
        if (preview) {
          observed.displayPixels.fill(255)
          structuredClone(observed.displayPixels, { transfer: [observed.displayPixels.buffer] })
        }
        const cpuPreview = [...expected.displayPixels]
        structuredClone(expected.displayPixels, { transfer: [expected.displayPixels.buffer] })
        captures.push({ bitmap: Boolean(observed.bitmap), bytes, preview, expected: [...expected.pixels],
          cpuPreview, cpuCounts: expected.counts,
          retained: first && [...first], afterPreviewTransfer: observed.pixels && [...observed.pixels],
          counts: observed.counts, test: observed.test, recovery: observed.recovery?.code })
        if (frameId === 2) first = observed.pixels
      } finally { observed.bitmap?.close() }
    }
    const portable = await request(noByteReadback, { type: 'frame', frameId: 1, seconds: 1 / 30,
      outputs: { display: true, ownedPixels: true } })
    try {
      return { captures, portable: { bitmap: Boolean(portable.bitmap), pixels: [...portable.pixels],
        counts: portable.counts, test: portable.test } }
    } finally { portable.bitmap?.close() }
  } finally {
    gpu.terminate()
    cpu.terminate()
    noByteReadback.terminate()
    dispose()
  }
}
