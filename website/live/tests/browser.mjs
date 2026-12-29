import { strict as assert } from 'node:assert'
import { spawn } from 'node:child_process'
import { createServer } from 'node:http'
import { once } from 'node:events'
import { mkdir, mkdtemp, readFile, rm, writeFile } from 'node:fs/promises'
import { tmpdir } from 'node:os'
import { extname, join, resolve, sep } from 'node:path'
import { setTimeout as delay } from 'node:timers/promises'
import { cpuReferences, deliveryScene, sha256, verifyDeliveryFrame, verifyReferenceFrame } from './cpu-reference.mjs'
import { expectTraffic } from './frame-traffic.mjs'
import { drawCheckerFixtures } from './browser-shader.mjs'

const root = resolve(process.argv[2])
const base = process.argv[3] ?? '/freej/'
const screenshots = process.env.FREEJ_BROWSER_SCREENSHOTS
const viewport = process.env.FREEJ_BROWSER_VIEWPORT
const shaderContract = process.env.FREEJ_BROWSER_SHADER_CONTRACT === '1'
const references = await cpuReferences(name => readFile(join(root, 'freej-live', 'examples', name), 'utf8'))
const types = { '.js': 'text/javascript', '.mjs': 'text/javascript', '.wasm': 'application/wasm',
                '.html': 'text/html', '.css': 'text/css', '.svg': 'image/svg+xml' }
const server = createServer(async (req, res) => {
  const path = new URL(req.url, 'http://localhost').pathname
  if (path === base + 'freej-live/examples/redirect.js') {
    res.writeHead(302, { Location: './scene.js' }).end()
    return
  }
  const rest = path.startsWith(base) ? path.slice(base.length) : ''
  const file = resolve(root, rest.endsWith('/') ? rest + 'index.html' : rest)
  if (rest && file.startsWith(root + sep)) {
    try {
      const body = await readFile(file)
      res.writeHead(200, { 'Content-Type': types[extname(file)] ?? 'application/octet-stream' })
      res.end(body)
      return
    } catch (error) {
      if (error.code !== 'ENOENT' && error.code !== 'EISDIR') throw error
    }
  }
  res.writeHead(404).end()
})
server.listen(0, '127.0.0.1')
await once(server, 'listening')
const origin = 'http://127.0.0.1:' + server.address().port
const profile = await mkdtemp(join(tmpdir(), 'freej-chrome-'))
const browser = spawn(process.env.CHROME_BIN ?? 'google-chrome', [
  '--headless', ...(shaderContract ? ['--use-angle=swiftshader', '--enable-unsafe-swiftshader'] : ['--disable-gpu']),
  '--disable-dev-shm-usage', '--no-first-run',
  '--user-data-dir=' + profile, '--remote-debugging-port=0', 'about:blank'
], { stdio: ['ignore', 'ignore', 'pipe'] })
let browserFailure
browser.on('error', error => { browserFailure = error })
let browserMessages = ''
browser.stderr.on('data', data => { browserMessages = (browserMessages + data).slice(-2000) })
let socket

async function until(probe) {
  const deadline = Date.now() + 20000
  while (Date.now() < deadline) {
    if (browserFailure) throw browserFailure
    if (browser.exitCode !== null) throw new Error('Chrome exited: ' + browserMessages)
    const result = await probe()
    if (result) return result
    await delay(50)
  }
  throw new Error('Timed out waiting for a browser result.')
}

try {
  const port = await until(async () => {
    try { return (await readFile(join(profile, 'DevToolsActivePort'), 'utf8')).split('\n')[0] }
    catch (error) { if (error.code !== 'ENOENT') throw error }
  })
  const tabs = await (await fetch('http://127.0.0.1:' + port + '/json/list')).json()
  socket = new WebSocket(tabs.find(tab => tab.type === 'page').webSocketDebuggerUrl)
  await Promise.race([once(socket, 'open'), once(socket, 'error').then(() => { throw Error('Chrome socket failed') })])
  let id = 0
  const pending = new Map()
  socket.addEventListener('message', ({ data }) => {
    const message = JSON.parse(data)
    if (!pending.has(message.id)) return
    const { done, fail, timer } = pending.get(message.id)
    clearTimeout(timer)
    pending.delete(message.id)
    if (message.error) fail(Error(message.error.message))
    else done(message.result)
  })
  function call(method, params = {}) {
    return new Promise((done, fail) => {
      const request = ++id
      const timer = setTimeout(() => {
        pending.delete(request)
        fail(Error('Chrome command timed out: ' + method))
      }, 20000)
      pending.set(request, { done, fail, timer })
      socket.send(JSON.stringify({ id: request, method, params }))
    })
  }
  async function evaluate(expression) {
    const result = await call('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true })
    if (result.exceptionDetails) throw new Error(result.exceptionDetails.exception?.description ?? result.exceptionDetails.text)
    return result.result.value
  }
  async function visit(path, selector) {
    await call('Page.navigate', { url: origin + base + path })
    await until(() => evaluate(`document.readyState === 'complete' &&
       location.pathname === ${JSON.stringify(base + path)} &&
       !!document.querySelector(${JSON.stringify(selector)})`).catch(() => false))
    if (viewport) {
      const observed = await evaluate(`(() => {
        const root = document.documentElement;
        const baseSize = parseFloat(getComputedStyle(root).fontSize);
        root.style.setProperty('font-size', (baseSize * ${font} / 100) + 'px', 'important');
        return { width: innerWidth, height: innerHeight, dpr: devicePixelRatio,
          fontPercent: 100 * parseFloat(getComputedStyle(root).fontSize) / baseSize };
      })()`)
      assert.deepEqual(observed, { width, height, dpr, fontPercent: font })
    }
  }
  async function screenshot(name) {
    if (!screenshots) return
    const { data } = await call('Page.captureScreenshot', { format: 'png' })
    await writeFile(join(screenshots, name + '.png'), Buffer.from(data, 'base64'))
  }
  if (viewport && !/^\d+x\d+@(1|2)\/(100|150)$/.test(viewport))
    throw Error('Expected FREEJ_BROWSER_VIEWPORT=WIDTHxHEIGHT@DPR/FONT_PERCENT')
  const [width, height, dpr, font] = (viewport ?? '').split(/[x@/]/).map(Number)
  if (viewport) {
    await call('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: dpr, mobile: false })
  }
  if (screenshots) await mkdir(screenshots, { recursive: true })

  await visit('freej-live/examples/', 'button[data-play]')
  if (shaderContract) {
    const bytes = await readFile(new URL('../../../tests/gpu/shader-checker.json', import.meta.url))
    const fixtures = JSON.parse(bytes)
    const path = base + 'freej-live/shader-operations.mjs'
    const evidence = await evaluate(`(${drawCheckerFixtures})(${JSON.stringify(path)},${JSON.stringify(fixtures)})`)
    assert.equal(evidence.fixtureSha256, sha256(bytes))
    assert.match(evidence.renderer, /SwiftShader/i)
    assert.equal(evidence.captures.length, fixtures.cases.length)
    for (const [index, fixture] of fixtures.cases.entries()) {
      const capture = evidence.captures[index]
      assert.equal(capture.name, fixture.name)
      assert.equal(capture.bytes.length, fixture.width * fixture.height * 4)
      assert.equal(sha256(Uint8Array.from(capture.bytes)), fixture.sha256)
      const { width, height } = fixture
      const cornerOffsets = [0, width - 1, (height - 1) * width, height * width - 1].map(pixel => pixel * 4)
      assert.deepEqual(cornerOffsets.map(offset => capture.bytes.slice(offset, offset + 4)), fixture.corners)
    }
    assert.deepEqual(evidence.controls.map(control => control.mutation), ['bindings', 'seed', 'origin', 'alpha', 'coefficient'])
    for (const control of evidence.controls) {
      assert.equal(control.bytes.length, fixtures.cases[1].width * fixtures.cases[1].height * 4)
      assert.notEqual(sha256(Uint8Array.from(control.bytes)), fixtures.cases[1].sha256, control.mutation)
    }
    if (process.env.FREEJ_BROWSER_SHADER_EVIDENCE)
      await writeFile(process.env.FREEJ_BROWSER_SHADER_EVIDENCE, JSON.stringify(evidence, null, 2) + '\n')
    console.log('PASS WebGL 2 shader contract: two exact offscreen fixtures and five detecting mutations')
  }
  await evaluate(`document.querySelector('[data-play="inline"]').click();
    document.querySelector('[data-play="external"]').click()`)
  const states = await until(async () => {
    const values = await evaluate(`['inline','external'].map(id =>
       document.querySelector('#' + id + '-status').textContent)`)
    return values.every(value => value && value !== 'Loading') && values
  })
  assert.deepEqual(states, ['Playing', 'Playing'])
  const previous = await evaluate(`document.querySelector('#external-output').toDataURL()`)
  await until(() => evaluate(`document.querySelector('#external-output').toDataURL() !== ${JSON.stringify(previous)}`))
  assert.equal(await evaluate(`document.querySelector('#inline-output').getContext('2d').getImageData(160,96,1,1).data[3]`), 255)
  const stopped = await evaluate(`document.querySelector('[data-play="external"]').click();
    document.querySelector('#external-output').toDataURL()`)
  await delay(300)
  assert.equal(await evaluate(`document.querySelector('#external-output').toDataURL()`), stopped)
  assert.match(await evaluate(`(async () => {
    const {playFreej} = await import('../player.mjs');
    return await new Promise(resolve => playFreej(
      document.querySelector('#external-output'), {url:'http://example.invalid/scene.js'},
      {onError: error => resolve(error.message)}));
  })()`), /same origin/)
  assert.equal(await evaluate(`(async () => {
    const {playFreej} = await import('../player.mjs');
    return await new Promise((resolve, reject) => {
      const instance = playFreej(document.querySelector('#external-output'), {url:'./redirect.js'}, {
        onFrame() { instance.stop(); resolve(true) },
        onError: reject
      });
    });
  })()`), true)

  await visit('guide/browser.html', '.live-demo button')
  await evaluate(`document.querySelector('.live-demo button').click()`)
  await until(() => evaluate(`document.querySelector('.live-demo [role=status]').textContent === 'Playing'`))
  assert.equal(await evaluate(`document.querySelector('.live-demo canvas').getContext('2d').getImageData(0,0,1,1).data[3]`), 255)
  await screenshot('player')
  console.log('PASS browser canvas, inline script, same-origin script file, cross-origin rejection and VitePress demo')

  await visit('freej-live/examples/controls.html', '#play')
  assert.equal(await evaluate(`document.querySelector('#status').value`), 'Ready')
  await evaluate(`document.querySelector('#play').click()`)
  await until(() => evaluate(`document.querySelector('#status').value === 'Playing'`))
  const colorAt = (x, y) => evaluate(`Array.from(document.querySelector('#output').getContext('2d')
    .getImageData(${x}, ${y}, 1, 1).data).join(',')`)
  const point = (x, y) => evaluate(`(() => {
    const canvas = document.querySelector('#output')
    const bounds = canvas.getBoundingClientRect()
    return { x: bounds.left + ${x} * bounds.width / canvas.width,
             y: bounds.top + ${y} * bounds.height / canvas.height }
  })()`)
  const mouse = await point(80, 48)
  await call('Input.dispatchMouseEvent', { type: 'mouseMoved', ...mouse })
  await until(async () => await colorAt(80, 48) === '55,200,188,255')
  await call('Input.dispatchMouseEvent', { type: 'mousePressed', ...mouse, button: 'left', clickCount: 1 })
  await call('Input.dispatchMouseEvent', { type: 'mouseReleased', ...mouse, button: 'left', clickCount: 1 })
  await until(async () => await colorAt(80, 48) === '242,157,84,255')
  await screenshot('controls-pointer')
  const touch = await point(240, 144)
  await call('Input.dispatchTouchEvent', { type: 'touchStart', touchPoints: [touch] })
  await until(async () => await colorAt(240, 144) === '242,157,84,255')
  await call('Input.dispatchTouchEvent', { type: 'touchEnd', touchPoints: [] })
  await until(async () => await colorAt(240, 144) === '55,200,188,255')
  await evaluate(`document.querySelector('#center').click()`)
  await until(async () => await colorAt(160, 96) === '242,157,84,255')

  const paused = await evaluate(`document.querySelector('#pause').click();
    document.querySelector('#output').toDataURL()`)
  assert.equal(await evaluate(`document.querySelector('#status').value`), 'Paused')
  await screenshot('controls-paused')
  await delay(150)
  assert.equal(await evaluate(`document.querySelector('#output').toDataURL()`), paused)
  await evaluate(`document.querySelector('#play').click()`)
  await until(() => evaluate(`document.querySelector('#output').toDataURL() !== ${JSON.stringify(paused)}`))
  await screenshot('controls-resumed')
  await evaluate(`document.querySelector('#stop').click(); document.querySelector('#play').click()`)
  await until(async () => await colorAt(160, 96) === '55,200,188,255')
  await screenshot('controls-restarted')
  await evaluate(`document.querySelector('#stop').click()`)
  console.log('PASS packaged controls example, CSS-scaled mouse and touch input, manual click, pause, resume and restart')

  await evaluate(`(async () => {
    const {createFreejPlayer} = await import('../player.mjs')
    const canvas = document.createElement('canvas')
    canvas.width = canvas.height = 16
    window.times = []
    window.ends = 0
    window.playback = createFreejPlayer(canvas, {text: 'function scene(frame) { return frame.vector(() => {}) }'}, {
      duration: 0.35, loop: true,
      onFrame(seconds) { times.push(seconds) },
      onEnded() { ends++ }
    })
    playback.play()
  })()`)
  await until(() => evaluate(`times.some((seconds, index) => index > 0 && seconds < times[index - 1])`))
  const timing = await evaluate(`({
    startsAtZero: times[0] === 0,
    belowDuration: times.every(seconds => seconds >= 0 && seconds < 0.35),
    ends
  })`)
  assert.deepEqual(timing, { startsAtZero: true, belowDuration: true, ends: 0 })
  await evaluate(`playback.setLoop(false)`)
  await until(() => evaluate(`ends === 1`))
  assert.equal(await evaluate(`times.at(-1)`), 0.35)
  assert.equal(await evaluate(`playback.sendPointer({type: 'click', x: 4, y: 4})`), false)
  console.log('PASS timed playback, clock wrap, live loop toggle and natural end')

  await visit('freej-live/examples/svg.html', '#play')
  assert.equal(await evaluate(`document.querySelector('#status').value`), 'Ready')
  await evaluate(`document.querySelector('#play').click()`)
  await until(() => evaluate(`document.querySelector('#status').value === 'Playing'`))
  const svgFrame = await evaluate(`document.querySelector('#output').toDataURL()`)
  await until(() => evaluate(`document.querySelector('#output').toDataURL() !== ${JSON.stringify(svgFrame)}`))
  assert.equal(await colorAt(96, 96), '0,0,0,0')
  assert.equal(await colorAt(122, 96), '57,192,185,255')
  assert.equal(await colorAt(268, 96), '98,113,217,255')

  const clickAt = async (x, y) => {
    const position = await point(x, y)
    await call('Input.dispatchMouseEvent', { type: 'mousePressed', ...position, button: 'left', clickCount: 1 })
    await call('Input.dispatchMouseEvent', { type: 'mouseReleased', ...position, button: 'left', clickCount: 1 })
  }
  await clickAt(268, 96)
  await until(async () => await colorAt(268, 96) === '242,119,107,255')
  await screenshot('svg-picked')
  assert.equal(await colorAt(96, 96), '0,0,0,0')
  assert.equal(await colorAt(122, 96), '57,192,185,255')
  const stoppedSvg = await evaluate(`document.querySelector('#stop').click();
    document.querySelector('#output').toDataURL()`)
  assert.equal(await evaluate(`document.querySelector('#status').value`), 'Stopped')
  await delay(300)
  assert.equal(await evaluate(`document.querySelector('#output').toDataURL()`), stoppedSvg)
  console.log('PASS packaged SVG worker, animated bolt, transparent hole, CSS-scaled picking, recolor and stop')

  // The committed pixel references are checked at the worker boundary, before
  // the player adds a Canvas 2D compositor and browser alpha conversion.
  for (const fixture of references) {
    for (let repeat = 0; repeat < 2; ++repeat) {
      const { source, width, height, ticks } = fixture
      const captures = await evaluate(`(async () => {
        const worker = new Worker('../worker.mjs', { type: 'module' });
        const request = data => new Promise((resolve, reject) => {
          worker.onmessage = ({ data: result }) => result.type === 'error'
            ? reject(new Error(result.message)) : resolve(result);
          worker.onerror = event => reject(new Error(event.message));
          worker.postMessage(data);
        });
        try {
          const input = ${JSON.stringify({ source, width, height, ticks: ticks.map(tick => tick.slice(0, 2)) })};
          const { type } = await request({ type: 'load', source: input.source, width: input.width, height: input.height });
          if (type !== 'ready') throw Error('Expected a ready worker');
          const captures = [];
          for (const [seconds, pointerEvents] of input.ticks) {
            const frame = await request({ type: 'frame', seconds, pointerEvents });
            if (frame.type !== 'frame' || !(frame.pixels instanceof Uint8ClampedArray))
              throw Error('Expected transferred CPU RGBA8 bytes');
            const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', frame.pixels));
            captures.push([frame.pixels.length, Array.from(digest, byte => byte.toString(16).padStart(2, '0')).join('')]);
          }
          return captures;
        } finally { worker.terminate(); }
      })()`)
      assert.equal(captures.length, ticks.length)
      captures.forEach(([size, hash], index) => verifyReferenceFrame(fixture, index, size, hash))
    }
    console.log(`PASS browser CPU worker reference ${fixture.name}, ${fixture.ticks.length} ticks per run, 2 runs`)
  }

  const { sequences, diagnostics } = await evaluate(`(async () => {
    const { createSceneRuntime } = await import('../scene-runtime.mjs');
    const host = await createSceneRuntime(await WebAssembly.compileStreaming(fetch('../freej-web.wasm')),
      undefined, { frameStatsLimit: 8 });
    host.load(${JSON.stringify(deliveryScene)}, 8, 8);
    try {
      const sequences = [];
      for (const mode of ['render', 'live']) {
        const calls = [];
        const count = await host.renderFrames({ mode, frames: 4, fps: 60,
          present(pixels, index, seconds) {
            calls.push(['present', Array.from(pixels), index, seconds]);
            pixels.fill(0);
          },
          async write(pixels, index, seconds) {
            if (index === 0) await new Promise(resolve => setTimeout(resolve, 40));
            calls.push(['write', Array.from(pixels), index, seconds]);
          }
        });
        sequences.push({ mode, count, calls });
      }
      return { sequences, diagnostics: host.frameStats() };
    } finally { host.close(); }
  })()`)
  assert.deepEqual(sequences.map(({ mode }) => mode), ['render', 'live'])
  for (const { count, calls } of sequences) {
    assert.equal(count, 4)
    assert.equal(calls.length, 8)
    calls.forEach(([type, pixels, index, seconds], i) => {
      assert.equal(type, i % 2 === 0 ? 'present' : 'write')
      verifyDeliveryFrame(pixels, index, seconds, Math.floor(i / 2))
    })
  }
  assert.deepEqual(diagnostics.frames.map(({ id, index, seconds, outcome }) => [id, index, seconds, outcome]),
    Array.from({ length: 8 }, (_, id) => [id, id % 4, (id % 4) / 60, 'completed']))
  expectTraffic(diagnostics.totals, {
    scene_calls: 8, wasm_output_copy_calls: 8, wasm_output_copy_bytes: 8 * 256,
    display_copy_calls: 8, display_copy_bytes: 8 * 256, display_delivery_calls: 8, display_delivery_bytes: 8 * 256,
    writer_calls: 8, writer_bytes: 8 * 256
  })
  console.log('PASS browser WASI dual output callback contract, 4 exact frames in each sequence mode')

  const playerTraffic = await evaluate(`(async () => {
    const { createFreejPlayer } = await import('../player.mjs');
    const NativeWorker = globalThis.Worker;
    const received = Promise.withResolvers(), shown = Promise.withResolvers(), failed = Promise.withResolvers();
    let release, player, plain, timer, gated = false;
    // Hold delivery of one actual worker message to trigger the stale-frame
    // route deterministically. WASI execution and transfer use the real worker.
    globalThis.Worker = class extends NativeWorker {
      set onmessage(handler) {
        super.onmessage = event => {
          if (!gated && event.data.type === 'frame') {
            gated = true;
            release = () => handler(event);
            received.resolve();
          } else handler(event);
        };
      }
    };
    const canvas = () => Object.assign(document.createElement('canvas'), { width: 8, height: 8 });
    const measuredCanvas = canvas(), plainCanvas = canvas();
    // Both players can have different animation times. A fixed color tests
    // enabled/disabled byte parity independently of the presentation clock.
    const scene = { text: 'function scene(frame) { return frame.vector(g => g.clear(0x123401ff)); }' };
    const deadline = new Promise((_, reject) => {
      timer = setTimeout(() => reject(Error('Held browser frame did not settle')), 10000);
    });
    const wait = promise => Promise.race([promise, failed.promise, deadline]);
    try {
      player = createFreejPlayer(measuredCanvas, scene, { frameStatsLimit: 4, onError: failed.reject,
        onFrame(seconds) { player.pause(); shown.resolve(seconds); } });
      const idle = player.frameStats();
      player.play();
      await wait(received.promise);
      const held = player.frameStats();
      player.pause();
      const deliver = release;
      release = undefined;
      deliver();
      const dropped = player.frameStats();
      player.play();
      const seconds = await wait(shown.promise);
      const completed = player.frameStats();
      globalThis.Worker = NativeWorker;
      const plainShown = Promise.withResolvers();
      plain = createFreejPlayer(plainCanvas, scene, { onError: failed.reject,
        onFrame() { plain.pause(); plainShown.resolve(); } });
      plain.play();
      await wait(plainShown.promise);
      const rgba = target => Array.from(target.getContext('2d').getImageData(0, 0, 8, 8).data);
      return { idle, held, dropped, completed, seconds,
        measuredPixels: rgba(measuredCanvas), plainPixels: rgba(plainCanvas), plain: plain.frameStats() };
    } finally {
      clearTimeout(timer);
      player?.stop();
      plain?.stop();
      if (release) release();
      globalThis.Worker = NativeWorker;
    }
  })()`)
  const { idle, held, dropped, completed, seconds, measuredPixels, plainPixels, plain } = playerTraffic
  expectTraffic(idle.totals, {})
  assert.equal(plain, null)
  assert.equal(held.pending.length, 1)
  assert.equal(held.frames.length, 0)
  assert.equal(dropped.pending.length, 0)
  assert.equal(dropped.latest.id, held.pending[0].id)
  assert.equal(dropped.latest.seconds, held.pending[0].seconds)
  assert.equal(dropped.latest.outcome, 'dropped')
  const workerTraffic = { scene_calls: 1, wasm_output_copy_calls: 1, wasm_output_copy_bytes: 256,
    worker_transfer_calls: 1, worker_transfer_bytes: 256 }
  expectTraffic(dropped.latest.counts, { ...workerTraffic, dropped_presentations: 1 })
  assert.equal(completed.route, 'canvas2d-cpu-worker')
  assert.deepEqual(completed.pending, [])
  assert.deepEqual(completed.frames.map(({ id, outcome }) => [id, outcome]), [[0, 'dropped'], [1, 'completed']])
  assert.equal(completed.latest.seconds, seconds)
  expectTraffic(completed.latest.counts, { ...workerTraffic, present_calls: 1, present_bytes: 256 })
  expectTraffic(completed.totals, {
    scene_calls: 2, wasm_output_copy_calls: 2, wasm_output_copy_bytes: 512,
    worker_transfer_calls: 2, worker_transfer_bytes: 512, present_calls: 1, present_bytes: 256,
    dropped_presentations: 1
  })
  assert.deepEqual(measuredPixels, plainPixels)
  verifyDeliveryFrame(measuredPixels, 0, 0, 0)
  if (screenshots) await writeFile(join(screenshots, 'frame-traffic.json'), JSON.stringify({
    sequence: diagnostics,
    player: { idle, held, dropped, completed, seconds,
      pixelsSha256: sha256(Uint8Array.from(measuredPixels)) }
  }, null, 2) + '\n')
  console.log('PASS browser CPU worker traffic, held and dropped presentation, exact RGBA and disabled parity')
} finally {
  socket?.close()
  if (browser.exitCode === null && browser.pid) {
    browser.kill()
    await once(browser, 'exit')
  }
  server.close()
  await rm(profile, { recursive: true, force: true, maxRetries: 3 })
}
