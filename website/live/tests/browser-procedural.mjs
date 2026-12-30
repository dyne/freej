export async function exerciseProceduralChain(playerURL, sceneURL, renderer, ticks, install) {
  const { openWorker, dispose } = install(playerURL)
  const source = (await (await fetch(sceneURL)).text()).replace('function scene(', 'function renderProcedural(') + `
let expectedFrame = 0;
function scene(frame, seconds) {
  const [event] = frame.pointerEvents;
  if (frame.pointerEvents.length !== 1 || event.frameId !== ++expectedFrame || event.seconds !== seconds)
    throw Error("Procedural frame was repeated or reordered");
  const result = renderProcedural(frame, seconds);
  return event.cpuOnly ? frame.filter(result, "invert0r") : result;
}`
  const deadline = AbortSignal.timeout(20000)

  async function run(allowReadback, use) {
    const worker = openWorker({ allowReadback, disableAuditedEffects: true })
    const queued = []
    let waiting, id = 0
    const take = type => {
      const index = queued.findIndex(message => message.type === type || message.type === 'error')
      if (index >= 0) return Promise.resolve(queued.splice(index, 1)[0])
      deadline.throwIfAborted()
      return new Promise((resolve, reject) => {
        const expire = () => {
          waiting = null
          reject(Error('Procedural worker timed out waiting for ' + type))
        }
        waiting = { type, resolve(message) { deadline.removeEventListener('abort', expire); resolve(message) } }
        deadline.addEventListener('abort', expire, { once: true })
      })
    }
    worker.onmessage = ({ data }) => {
      if (waiting && (data.type === waiting.type || data.type === 'error')) {
        const { resolve } = waiting
        waiting = null
        resolve(data)
      } else queued.push(data)
    }
    worker.onerror = event => worker.onmessage({data: {type: 'error', message: event.message}})
    const request = async (data, reply) => {
      worker.postMessage(data)
      const result = await take(reply)
      if (result.type === 'error') throw Error(result.message)
      return result
    }
    try {
      if (renderer === 'webgl2') {
        const selection = await request({type: 'select-renderer', renderer, width: 32, height: 16}, 'renderer')
        if (selection.selected !== renderer) throw Error(selection.message)
      }
      await request({type: 'load', source, width: 32, height: 16, frameStats: true}, 'ready')
      return await use(async ([seconds, toggle], observe, cpuOnly = false) => {
        const frameId = ++id
        const pointerEvents = [{type: toggle ? 'click' : 'held', x: 16, y: 8, frameId, seconds, cpuOnly}]
        const result = await request({type: 'frame', frameId, seconds, pointerEvents,
          outputs: {display: true, ownedPixels: observe}}, 'frame')
        try {
          if (result.frameId !== frameId) throw Error('Wrong procedural picture identity')
          return { counts: result.counts, actual: result.test, epoch: result.resources?.epoch,
            bitmap: Boolean(result.bitmap), recovery: result.recovery,
            rgba: observe ? new Uint8Array(result.pixels.buffer).toBase64() : undefined }
        } finally { result.bitmap?.close() }
      }, request, take)
    } finally { worker.terminate() }
  }

  async function sequence(owned) {
    return run(owned, async frame => {
      const results = []
      for (const tick of ticks) results.push(await frame(tick, owned))
      return results
    })
  }

  try {
    const display = await sequence(false)
    const observed = await sequence(true)
    let faults
    if (renderer === 'webgl2') {
      faults = await run(true, async (frame, request, take) => {
        await request({type: 'test-arm', fault: 'generator-link'}, 'test-armed')
        const link = await frame([.25, false], true)
        await request({type: 'test-drain'}, 'test-drained')
        const afterLink = await frame([.25, false], true)
        if (afterLink.recovery) throw Error('Procedural worker still recovering after drain: ' + afterLink.recovery.code)
        const {lossSupported} = await request({type: 'test-arm', fault: 'between-passes'}, 'test-armed')
        if (!lossSupported) throw Error('Real context loss is unavailable')
        const lost = await frame([1.75, true], true)
        if (lost.recovery?.code !== 'webgl2-context-lost')
          throw Error('Procedural loss injection did not reach a draw: ' + lost.recovery?.code)
        await take('test-lost')
        await request({type: 'test-restore'}, 'test-restored')
        const afterLoss = await frame([1.875, false], true)
        const cpuOnly = await frame([0, true], true, true)
        const afterCpuOnly = await frame([0, false], true)
        return {link, afterLink, lost, afterLoss, cpuOnly, afterCpuOnly}
      })
    }
    return {display, observed, faults}
  } finally { dispose() }
}
