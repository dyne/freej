import { strict as assert } from 'node:assert'
import { spawn } from 'node:child_process'
import { createServer } from 'node:http'
import { once } from 'node:events'
import { mkdir, mkdtemp, open, readFile, rm, writeFile } from 'node:fs/promises'
import { tmpdir } from 'node:os'
import { extname, join, resolve, sep } from 'node:path'
import { setTimeout as delay } from 'node:timers/promises'
import { gzipSync } from 'node:zlib'
import { browserMatrixCohorts, runBrowserMatrix, runBrowserPhysicalIdentity, runBrowserPhysicalTrial } from './browser-matrix.mjs'
import { verifyPhysicalPackage } from './browser-physical.mjs'
import { cpuReferences, deliveryScene, sha256, verifyDeliveryFrame, verifyReferenceFrame } from './cpu-reference.mjs'
import { expectTraffic } from './frame-traffic.mjs'
import { drawCheckerFixtures } from './browser-shader.mjs'
import { exerciseIntegerComposition } from './browser-compose.mjs'
import { exerciseLinearBlends } from './browser-blend.mjs'
import { exerciseIntegerColor, exerciseTexturePool } from './browser-color.mjs'
import { exerciseIntegerTransitions, exerciseTransitionSequence, installTransitionPlaybackProbe } from './browser-transition.mjs'
import { exerciseRecovery, installRecoveryWorker, showRecoveredPlayer, verifyPlayerResize } from './browser-recovery.mjs'
import { exerciseAutomaticSelection, exerciseHdBudget, exerciseWorkerDisplay } from './browser-display.mjs'
import { exerciseHdAdmission, exerciseHdDelivery, exerciseHdLifetimes, hdCases,
  verifyHdAdmission, verifyHdDelivery, verifyHdDemo, verifyHdLifetimes } from './browser-hd.mjs'
import { exerciseSvgRetention } from './browser-svg.mjs'
import { exerciseObservation } from './browser-observation.mjs'
import { captureIndexedStream, exerciseIndexedDelivery, exerciseIndexedRollback, indexedScene } from './browser-delivery.mjs'
import { colorCases, colorSource, verifyColorExample } from './color-reference.mjs'
import { exerciseWorkerGenerators } from './browser-generator.mjs'
import { generatorCases, generatorPixels, generatorScene, pluginSource } from './generator-reference.mjs'
import { exerciseProceduralChain } from './browser-procedural.mjs'
import { proceduralPixels, proceduralTicks } from './procedural-reference.mjs'
import { exerciseConvolutionControl, exerciseGaussianBudget, exerciseGlowControls, exerciseWorkerSpatial } from './browser-gaussian.mjs'
import { gaussianFixtures, gaussianPixels, gaussianScene, gaussianWeights } from './gaussian-reference.mjs'
import { convolutionFixtures, convolutionPixels, convolutionScene, kernels } from './convolution-reference.mjs'
import { glowDefaults, glowFixtures, glowFixturePixels, glowFixtureScene, glowPixels } from './glow-reference.mjs'

const root = resolve(process.argv[2])
const base = process.argv[3] ?? '/freej/'
const flags = process.argv.slice(4)
const webglRequired = flags.includes('--webgl-required')
const hdOnly = flags.includes('--hd-only')
const disableWebgl = flags.includes('--disable-webgl')
const breakShader = flags.includes('--break-presentation-shader')
if (flags.some(flag => !['--webgl-required', '--disable-webgl', '--break-presentation-shader', '--hd-only'].includes(flag)) ||
    (disableWebgl || breakShader) && (!webglRequired || hdOnly) || disableWebgl && breakShader)
  throw Error('Usage: browser.mjs SITE_DIRECTORY [BASE] [--webgl-required] [--hd-only] [--disable-webgl | --break-presentation-shader]')
const screenshots = process.env.FREEJ_BROWSER_SCREENSHOTS
const viewport = process.env.FREEJ_BROWSER_VIEWPORT
const indexedExport = process.env.FREEJ_BROWSER_INDEXED_EXPORT
const indexedExportURL = base + '__test/indexed-rgba'
let indexedSink
const deliveryCapture = process.env.FREEJ_BROWSER_DELIVERY_CAPTURE
const deliveryCapturePath = base + '__test/delivery-rgba/'
if (indexedExport && (!webglRequired || disableWebgl || breakShader))
  throw Error('Indexed export requires the enabled WebGL lane')
const shaderContract = !disableWebgl && (webglRequired || process.env.FREEJ_BROWSER_SHADER_CONTRACT === '1')
const rendererSelection = webglRequired || process.env.FREEJ_BROWSER_RENDERER_SELECTION === '1'
const manifest = await readFile(join(root, 'freej-live', 'deployment.json'))
const { version, assets } = JSON.parse(manifest)
assert.equal(version, 1)
const assetPath = file => base + 'freej-live/' + file + '?v=' + assets[file]
const requests = []
let brokenWorker
if (breakShader) {
  const worker = await readFile(join(root, 'freej-live', 'worker.mjs'), 'utf8')
  const valid = 'pixel = vec4(sourceIsBgra ? bytes.bgra : bytes) / 255.0;'
  assert.equal(worker.split(valid).length, 2, 'The broken-program control must mutate exactly one presentation shader')
  brokenWorker = worker.replace(valid, 'pixel = freej_broken_shader(frameTexture);')
}
const composeFixture = base + '__test/webgl-compose.mjs'
const quantizedFixture = base + '__test/webgl-compose-float.mjs'
const reversedBlendFixture = base + '__test/webgl-blend-reversed.mjs'
const channelColorFixture = base + '__test/webgl-color-channels.mjs'
const thresholdColorFixture = base + '__test/webgl-color-threshold.mjs'
const reversedMatteFixture = base + '__test/webgl-transition-matte.mjs'
const truncatedGaussianFixture = base + '__test/webgl-gaussian-truncated.mjs'
const reversedConvolutionFixture = base + '__test/webgl-convolution-reversed.mjs'
const hiddenGlowFixture = base + '__test/webgl-glow-hidden.mjs'
const composeSource = webglRequired ? await readFile(new URL('../webgl-compose.mjs', import.meta.url), 'utf8') : ''
const alphaMath = 'Math.round(a * node.opacity)'
const subtraction = 'after = max(over, under) - under;'
const shaderMutations = new Map([
  [channelColorFixture, ['ivec4(texelFetch(sourceTexture, ivec2(gl_FragCoord.xy), 0).bgra)',
                         'ivec4(texelFetch(sourceTexture, ivec2(gl_FragCoord.xy), 0))']],
  [thresholdColorFixture, ['distance <= p.z ? 0 : 255', 'distance < p.z ? 0 : 255']],
  [truncatedGaussianFixture, ['pixel = (sum + 8192u) / 16384u;',
    'pixel = (sum + (direction.x != 0 ? 0u : 8192u)) / 16384u;']],
  [reversedConvolutionFixture, ['sum += ivec3(texelFetch(sourceTexture, sampleAt, 0).rgb) * weights[i];',
    'sum += ivec3(texelFetch(sourceTexture, sampleAt, 0).rgb) * weights[8 - i];']],
  [hiddenGlowFixture, ['if (peak >= p.y) maskAlpha = source.a;', 'if (peak >= p.y) maskAlpha = 255u;']],
  [reversedMatteFixture, ['texelFetch(matteTexture, at, 0).bgr', 'texelFetch(matteTexture, at, 0).rgb']]
])
const matrixFile = process.env.FREEJ_BROWSER_MATRIX
const matrixRevision = process.env.FREEJ_BROWSER_MATRIX_COMMIT
const physicalIdentity = process.env.FREEJ_BROWSER_PHYSICAL_IDENTITY === '1'
const trialIndex = process.env.FREEJ_BROWSER_PHYSICAL_TRIAL
const physicalTrial = trialIndex === undefined ? null : browserMatrixCohorts[Number(trialIndex)]
if (trialIndex !== undefined && (!/^\d+$/.test(trialIndex) || !physicalTrial || physicalIdentity))
  throw Error('Expected one valid physical browser cohort index')
const physicalBrowser = physicalIdentity || Boolean(physicalTrial)
if (matrixFile && (!webglRequired || disableWebgl || breakShader || hdOnly || !/^[0-9a-f]{40}$/.test(matrixRevision ?? '')))
  throw Error('Matrix requires enabled WebGL and a full FREEJ_BROWSER_MATRIX_COMMIT')
if (physicalBrowser && (!matrixFile || process.platform !== 'win32' || !process.env.CHROME_BIN || screenshots || viewport))
  throw Error('Physical collection requires a Windows browser, a matrix file and no screenshot or viewport overrides')
const packageIdentity = physicalBrowser &&
  await verifyPhysicalPackage(root, manifest, process.env.FREEJ_BROWSER_PACKAGE_SHA256)
const matrixWorker = matrixFile && await readFile(join(root, 'freej-live', 'worker.mjs'), 'utf8')
const matrixVariants = new Map()
if (matrixWorker) {
  function variant(name, original, replacement) {
    assert.equal(matrixWorker.split(original).length, 2, 'expected one benchmark hook: ' + name)
    // Keep the worker in the package directory so its relative inputs resolve.
    matrixVariants.set(base + 'freej-live/matrix-' + name + '.mjs', matrixWorker.replace(original, replacement))
  }
  variant('presentation',
    'const useCpu = observation && plan.passes < 2 && !plan.effectPasses && !plan.generationPasses;',
    'const useCpu = true;')
  variant('unfused', 'const plan = planComposition(graph);',
    'const plan = planComposition(graph, { fuseColor: false });')
}
const references = await cpuReferences(name => readFile(join(root, 'freej-live', 'examples', name), 'utf8'))
const types = { '.js': 'text/javascript', '.mjs': 'text/javascript', '.wasm': 'application/wasm',
                '.html': 'text/html', '.css': 'text/css', '.svg': 'image/svg+xml' }
const physicalCaptureURL = base + '__test/physical-rgba'
const server = createServer(async (req, res) => {
  const url = new URL(req.url, 'http://localhost')
  const path = url.pathname
  requests.push(path + url.search)
  if (physicalTrial && path.startsWith(physicalCaptureURL + '/') && req.method === 'POST') {
    try {
      const name = path.slice(physicalCaptureURL.length + 1)
      assert.match(name, /^(cpu|gpu)\/[0-3]$/)
      const length = physicalTrial.width * physicalTrial.height * 4
      assert.equal(req.headers['content-length'], String(length))
      const chunks = []
      let size = 0
      for await (const chunk of req) {
        size += chunk.length
        assert.ok(size <= length)
        chunks.push(chunk)
      }
      assert.equal(size, length)
      await mkdir(matrixFile + '.rgba', { recursive: true })
      await writeFile(join(matrixFile + '.rgba', name.replace('/', '-') + '.gz'),
        gzipSync(Buffer.concat(chunks)), { flag: 'wx' })
      res.writeHead(204).end()
    } catch (error) {
      res.writeHead(400).end(error.message)
    }
    return
  }
  if (indexedSink && path === indexedExportURL && req.method === 'POST') {
    try {
      const { handle, index, fps, frames } = indexedSink
      const length = 320 * 192 * 4
      assert.equal(req.headers['x-frame-index'], String(index))
      assert.equal(req.headers['x-scene-seconds'], String(index / fps))
      assert.equal(req.headers['content-length'], String(length))
      assert.ok(index < frames)
      const chunks = []
      for await (const chunk of req) chunks.push(chunk)
      const bytes = Buffer.concat(chunks)
      assert.equal(bytes.length, length)
      const result = await handle.write(bytes, 0, bytes.length, index * length)
      assert.equal(result.bytesWritten, length)
      indexedSink.index++
      res.writeHead(204).end()
    } catch (error) {
      res.writeHead(400).end(error.message)
    }
    return
  }
  if (deliveryCapture && path.startsWith(deliveryCapturePath) && req.method === 'POST') {
    try {
      const name = path.slice(deliveryCapturePath.length)
      assert.match(name, /^(cpu-record|webgl2-combined)-(30|60)\.rgba$/)
      const length = 12 * 320 * 192 * 4
      assert.equal(req.headers['content-length'], String(length))
      const chunks = []
      let size = 0
      for await (const chunk of req) {
        size += chunk.length
        assert.ok(size <= length)
        chunks.push(chunk)
      }
      assert.equal(size, length)
      await mkdir(deliveryCapture, { recursive: true })
      await writeFile(join(deliveryCapture, name), Buffer.concat(chunks), { flag: 'wx' })
      res.writeHead(204).end()
    } catch (error) {
      res.writeHead(400).end(error.message)
    }
    return
  }
  if (matrixVariants.has(path)) {
    res.writeHead(200, { 'Content-Type': 'text/javascript', 'Cache-Control': 'no-store' })
    res.end(matrixVariants.get(path))
    return
  }
  if (webglRequired && path === reversedBlendFixture) {
    assert.equal(composeSource.split(subtraction).length, 2, 'the linear negative control must reverse one subtraction')
    res.writeHead(200, { 'Content-Type': 'text/javascript', 'Cache-Control': 'no-store' })
    res.end(composeSource.replace(subtraction, 'after = max(over, under) - over;'))
    return
  }
  if (webglRequired && shaderMutations.has(path)) {
    const [before, after] = shaderMutations.get(path)
    assert.equal(composeSource.split(before).length, 2, 'each control mutates one shader expression')
    res.writeHead(200, { 'Content-Type': 'text/javascript', 'Cache-Control': 'no-store' })
    res.end(composeSource.replace(before, after))
    return
  }
  if (webglRequired && (path === composeFixture || path === quantizedFixture)) {
    assert.equal(composeSource.split(alphaMath).length, 2, 'the float32 negative control must mutate one opacity table')
    res.writeHead(200, { 'Content-Type': 'text/javascript', 'Cache-Control': 'no-store' })
    res.end(path === composeFixture ? composeSource : composeSource.replace(alphaMath,
      'Math.round(a * Math.fround(node.opacity))'))
    return
  }
  if (path === base + 'freej-live/examples/redirect.js') {
    res.writeHead(302, { Location: './scene.js' }).end()
    return
  }
  const rest = path.startsWith(base) ? path.slice(base.length) : ''
  const file = resolve(root, rest.endsWith('/') ? rest + 'index.html' : rest)
  if (rest && file.startsWith(root + sep)) {
    try {
      const body = brokenWorker && rest === 'freej-live/worker.mjs' ? brokenWorker : await readFile(file)
      if (rest.startsWith('freej-live/') && ['embed.mjs', 'player.mjs', 'worker.mjs', 'freej-web.wasm']
        .includes(rest.slice('freej-live/'.length)))
        res.setHeader('Access-Control-Allow-Origin', '*')
      const versioned = rest.startsWith('freej-live/') && url.searchParams.has('v')
      if (versioned && url.searchParams.get('v') !== assets[rest.slice('freej-live/'.length)]) {
        res.writeHead(404).end()
        return
      }
      res.writeHead(200, { 'Content-Type': types[extname(file)] ?? 'application/octet-stream',
        'Cache-Control': versioned && !brokenWorker ? 'public, max-age=31536000, immutable' : 'no-store' })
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
  '--headless', ...(physicalBrowser ? ['--use-angle=d3d11', '--disable-software-rasterizer',
    '--disable-background-networking', '--disable-component-update', '--disable-sync', '--no-proxy-server']
    : shaderContract ? ['--use-angle=swiftshader', '--enable-unsafe-swiftshader'] : ['--disable-gpu']),
  ...(rendererSelection && !shaderContract ? ['--disable-software-rasterizer'] : []),
  '--disable-dev-shm-usage', '--no-first-run',
  '--user-data-dir=' + profile, '--remote-debugging-port=0', 'about:blank'
], { stdio: ['ignore', 'ignore', 'pipe'] })
let browserFailure
browser.on('error', error => { browserFailure = error })
let browserMessages = ''
browser.stderr.on('data', data => { browserMessages = (browserMessages + data).slice(-2000) })
let socket
let browserEndpoint

async function browserCommand(method) {
  const connection = new WebSocket(browserEndpoint)
  let timer
  const command = async () => {
    await once(connection, 'open')
    const response = once(connection, 'message')
    connection.send(JSON.stringify({ id: 1, method }))
    const [{ data }] = await response
    const reply = JSON.parse(data)
    if (reply.error) throw Error(reply.error.message)
    return reply.result
  }
  try {
    return await Promise.race([command(), new Promise((_, reject) => {
      timer = setTimeout(() => reject(Error('Browser command timed out: ' + method)), 5000)
    })])
  } finally { clearTimeout(timer); connection.close() }
}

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
  const [port, browserPath] = await until(async () => {
    try { return (await readFile(join(profile, 'DevToolsActivePort'), 'utf8')).trim().split(/\r?\n/) }
    catch (error) { if (error.code !== 'ENOENT') throw error }
  })
  browserEndpoint = 'ws://127.0.0.1:' + port + browserPath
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
  function call(method, params = {}, timeout = 20000) {
    return new Promise((done, fail) => {
      const request = ++id
      const timer = setTimeout(() => {
        pending.delete(request)
        fail(Error('Chrome command timed out: ' + method))
      }, timeout)
      pending.set(request, { done, fail, timer })
      socket.send(JSON.stringify({ id: request, method, params }))
    })
  }
  async function evaluate(expression, timeout) {
    const result = await call('Runtime.evaluate', { expression, returnByValue: true, awaitPromise: true }, timeout)
    if (result.exceptionDetails) throw new Error(result.exceptionDetails.exception?.description ?? result.exceptionDetails.text)
    return result.result.value
  }
  async function visit(path, selector) {
    await call('Page.navigate', { url: origin + base + path })
    await until(() => evaluate(`document.readyState === 'complete' &&
       location.pathname + location.search === ${JSON.stringify(base + path)} &&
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
  async function screenshot(name, targets) {
    if (!screenshots) return
    let alignment
    if (targets) {
      alignment = await evaluate(`(async () => {
        const targets = ${JSON.stringify(targets)}.map(selector => document.querySelector(selector))
        if (targets.some(target => !target || !target.getClientRects().length))
          throw Error('A screenshot target is missing or hidden')
        const before = scrollY
        const rects = targets.map(target => target.getBoundingClientRect())
        const top = Math.min(...rects.map(rect => rect.top))
        const bottom = Math.max(...rects.map(rect => rect.bottom))
        if (top < 0 || bottom > innerHeight)
          window.scrollTo({ top: before + (top + bottom - innerHeight) / 2, behavior: 'instant' })
        await new Promise(resolve => requestAnimationFrame(() => requestAnimationFrame(resolve)))
        return { before, viewport: [innerWidth, innerHeight],
          targets: targets.map(target => {
            const {left, top, right, bottom} = target.getBoundingClientRect()
            return {left, top, right, bottom}
          }) }
      })()`)
      for (const rect of alignment.targets)
        assert.ok(rect.left >= 0 && rect.top >= 0 && rect.right <= alignment.viewport[0] &&
          rect.bottom <= alignment.viewport[1], name + ' controls or outcome outside viewport: ' + JSON.stringify(alignment))
    }
    try {
      const { data } = await call('Page.captureScreenshot', { format: 'png' })
      await writeFile(join(screenshots, name + '.png'), Buffer.from(data, 'base64'))
      if (alignment) await writeFile(join(screenshots, name + '-bounds.json'), JSON.stringify(alignment) + '\n')
    } finally {
      if (alignment) await evaluate(`window.scrollTo({ top: ${alignment.before}, behavior: 'instant' })`)
    }
  }
  // Resource Timing includes page requests satisfied from the module or HTTP cache.
  const pageResources = () => evaluate(`performance.getEntriesByType('resource').map(({ name }) => {
    const url = new URL(name);
    return url.pathname + url.search;
  })`)
  if (viewport && !/^\d+x\d+@(1|2)\/(100|150)$/.test(viewport))
    throw Error('Expected FREEJ_BROWSER_VIEWPORT=WIDTHxHEIGHT@DPR/FONT_PERCENT')
  const [width, height, dpr, font] = (viewport ?? '').split(/[x@/]/).map(Number)
  if (viewport) {
    await call('Emulation.setDeviceMetricsOverride', { width, height, deviceScaleFactor: dpr, mobile: false })
  }
  if (screenshots) await mkdir(screenshots, { recursive: true })

  if (matrixFile) {
    await visit('freej-live/examples/', 'button[data-play]')
    const browserVersion = await call('Browser.getVersion')
    const runtime = physicalBrowser && { browser: browserVersion,
      executable_sha256: sha256(await readFile(process.env.CHROME_BIN)), node: process.version }
    const getGpu = async () => (await browserCommand('SystemInfo.getInfo')).gpu
    if (physicalTrial) {
      await runBrowserPhysicalTrial({ cohort: physicalTrial, root, base, assetPath, evaluate, matrixFile,
        matrixRevision, packageIdentity, runtime, matrixWorker, matrixVariants, captureURL: physicalCaptureURL,
        getGpu, getProcesses: async () => (await browserCommand('SystemInfo.getProcessInfo')).processInfo })
    } else if (physicalIdentity) {
      await runBrowserPhysicalIdentity({ assetPath, evaluate, matrixFile, matrixRevision, packageIdentity,
        runtime, getGpu,
        recoveryCheck: async () => {
          const recovery = await evaluate(`(${exerciseRecovery})(${JSON.stringify(assetPath('player.mjs'))},
            (${installRecoveryWorker}))`, 30_000)
          assert.equal(recovery.supported, true, 'physical lane requires real context loss and restoration')
          assert.deepEqual(recovery.frames.map(frame => frame.fault),
            ['before-upload', 'between-passes', 'before-publication', 'draw-error', 'fence-timeout'])
          for (const { recovered, restored } of recovery.frames) {
            assert.equal(recovered.counts.fallbacks, 1)
            assert.equal(recovered.counts.scene_calls, 1)
            assert.equal(restored.counts.scene_calls, 1)
            assert.equal(restored.counts.fallbacks, 0)
          }
          return recovery
        } })
    } else await runBrowserMatrix({ root, base, assets, assetPath, matrixFile, matrixRevision, matrixWorker, matrixVariants,
      browserPid: browser.pid, version: browserVersion, evaluate })
  } else {

  async function verifyHdPaths() {
    if (disableWebgl || breakShader) return
    const renderer = webglRequired ? 'webgl2' : 'cpu'
    if (!viewport) {
      await visit('freej-live/examples/hd.html', '#play')
      const captures = await evaluate(`(${exerciseHdDelivery})(${JSON.stringify(assetPath('player.mjs'))},
        ${JSON.stringify(hdCases)},${JSON.stringify(renderer)},${Boolean(screenshots)})`, 60000)
      verifyHdDelivery(captures, renderer)
      if (screenshots) {
        for (const [index, capture] of captures.entries()) {
          await writeFile(join(screenshots, `hd-${capture.width}-${hdCases[index].composite ? 'composite' : 'generated'}.png`),
            Buffer.from(capture.png, 'base64'))
          delete capture.png
        }
        await writeFile(join(screenshots, 'hd-delivery.json'), JSON.stringify(captures, null, 2) + '\n')
      }
      console.log(`PASS HD ${renderer} native-size generation and composition at both extents with exact preview and writer bytes`)
      const admission = await evaluate(`(${exerciseHdAdmission})(${JSON.stringify(assetPath('player.mjs'))},
        ${webglRequired})`, 60000)
      verifyHdAdmission(admission, webglRequired)
      const lifetimes = await evaluate(`(${exerciseHdLifetimes})(${JSON.stringify(assetPath('player.mjs'))},
        ${JSON.stringify(renderer)})`, 60000)
      verifyHdLifetimes(lifetimes, renderer)
      if (screenshots) await writeFile(join(screenshots, 'hd-admission-and-lifetimes.json'),
        JSON.stringify({ admission, lifetimes }, null, 2) + '\n')
      console.log(`PASS HD ${renderer} extent validation, default 1024 and loaded/idle accounting across four starts`)
    }
    const demo = await verifyHdDemo({ visit, evaluate, until, screenshot, call, renderer })
    if (screenshots) await writeFile(join(screenshots, 'hd-demo-layout.json'), JSON.stringify(demo, null, 2) + '\n')
    console.log(`PASS HD ${renderer} responsive player, logical pointer coordinates, pause, resume, restart and size error`)
  }

  async function verifyPublishedDelivery() {
    const current = webglRequired ? 'webgl2' : 'cpu'
    const cases = disableWebgl || breakShader ? [{ renderer: 'webgl2', output: 'combined', fps: 30, rollback: true }]
      : [{ renderer: current, output: 'preview', fps: 30 },
        ...[30, 60].map(fps => ({ renderer: current, output: current === 'cpu' ? 'record' : 'combined', fps })),
        ...(current === 'webgl2' ? [{ renderer: current, output: 'combined', fps: 30, recovery: true }] : []),
        ...(current === 'webgl2' && !viewport ? [{ renderer: current, output: 'record', fps: 30 }] : [])]
    const results = []
    const begin = requests.length
    for (const {renderer, output, fps, recovery, rollback = recovery} of cases) {
      const name = 'delivery-' + renderer + '-' + output + '-' + fps + (recovery ? '-recovery' : '')
      await visit('freej-live/examples/delivery.html?' + new URLSearchParams({ renderer, output, fps }), '#start')
      assert.deepEqual(await evaluate(`['renderer', 'mode', 'fps'].map(id => document.getElementById(id).value)`),
        [renderer, output, String(fps)])
      if (recovery) await evaluate(`(() => {
        const original = globalThis.Worker
        const { openWorker, dispose } = (${installRecoveryWorker})(${JSON.stringify(assetPath('player.mjs'))})
        const receipts = globalThis.deliveryReceipts = []
        globalThis.Worker = class {
          constructor() {
            globalThis.Worker = original
            const worker = openWorker({ fault: 'fence-timeout', allowReadback: true })
            dispose()
            worker.addEventListener('message', ({ data }) => {
              if (data.type === 'frame') receipts.push({
                bitmap: Boolean(data.bitmap), recovery: data.recovery, draws: data.counts.draw_passes
              })
            })
            return worker
          }
        }
      })()`)
      await evaluate(`document.querySelector('#start').click()`)
      await until(() => evaluate(`!document.querySelector('#start').disabled &&
        document.querySelector('#status').value !== 'Ready'`))
      let recovered
      if (recovery) {
        recovered = await evaluate(`(async () => ({
          status: document.querySelector('#status').value,
          bytes: [...new Uint8Array(await crypto.subtle.digest('SHA-256',
            await (await fetch(document.querySelector('#download').href)).arrayBuffer()))],
          receipts: globalThis.deliveryReceipts
        }))()`)
        assert.equal(recovered.receipts.length, 12)
        const first = recovered.receipts[0]
        assert.equal(first.recovery.code, 'webgl2-timeout')
        assert.equal(first.bitmap, false)
        assert.ok(first.draws > 0)
        const route = recovered.receipts.some(frame => frame.bitmap)
          ? 'mixed WebGL 2 and CPU fallback' : 'CPU recovery'
        const latest = recovered.receipts.findLast(frame => frame.recovery).recovery
        assert.equal(recovered.status, 'Preview and recording complete with ' + route +
          ' · 12 frames · ' + latest.message)
        await screenshot(name, ['form', '#rollback', '#status', '#download'])
        await screenshot(name + '-output', ['#status', '#download', '#output'])
      }
      if (rollback) {
        if (!recovery) {
          assert.match(await evaluate(`document.querySelector('#status').value`),
            disableWebgl ? /WebGL 2 is unavailable/ : /shader/i)
          await screenshot(name + '-rejected', ['form', '#rollback', '#status'])
        }
        await evaluate(`document.querySelector('#rollback').click()`)
        await until(() => evaluate(`!document.querySelector('#start').disabled && Boolean(document.querySelector('#download').href)`))
        assert.equal(await evaluate(`document.querySelector('#renderer').value`), 'cpu')
      }
      const result = await evaluate(`(async () => {
        const screenshotBytes = bytes => crypto.subtle.digest('SHA-256', bytes)
          .then(hash => [...new Uint8Array(hash)].map(byte => byte.toString(16).padStart(2, '0')).join(''))
        const canvas = document.querySelector('#output');
        const preview = !document.querySelector('#preview').hidden;
        const download = document.querySelector('#download');
        const result = { status: document.querySelector('#status').value, preview,
          width: canvas.width, height: canvas.height, name: download.getAttribute('download'), recording: null }
        if (preview) result.previewHash = await screenshotBytes(canvas.getContext('2d').getImageData(0, 0, canvas.width, canvas.height).data)
        if (!document.querySelector('#file').hidden) {
          const blob = await (await fetch(download.href)).blob();
          const bytes = await blob.arrayBuffer();
          result.recording = { length: bytes.byteLength, hash: await screenshotBytes(bytes),
            last: await screenshotBytes(bytes.slice(-320 * 192 * 4)) };
          if (${Boolean(deliveryCapture && !viewport && !rollback && output !== 'preview' &&
                         (renderer === 'cpu' || output === 'combined'))}) {
            const response = await fetch(${JSON.stringify(deliveryCapturePath + renderer + '-' + output + '-' + fps + '.rgba')},
              { method: 'POST', body: blob })
            if (!response.ok) throw Error(await response.text())
          }
        }
        return result;
      })()`)
      const expectedOutput = output === 'preview' ? 'Preview' : output === 'combined' ? 'Preview and recording' : 'Recording'
      const expectedRoute = renderer === 'webgl2' && output !== 'record' && !rollback ? 'WebGL 2' : 'CPU'
      assert.equal(result.status, expectedOutput + ' complete on ' + expectedRoute + ' · 12 frames')
      assert.deepEqual([result.width, result.height, result.preview], [320, 192, output !== 'record'])
      if (output === 'preview') assert.equal(result.recording, null)
      else {
        assert.equal(result.name, 'freej-320x192-' + fps + 'fps.rgba')
        assert.equal(result.recording.length, 12 * 320 * 192 * 4)
      }
      if (output === 'combined') assert.equal(result.previewHash, result.recording.last)
      if (recovered) assert.equal(Buffer.from(recovered.bytes).toString('hex'), result.recording.hash)
      await screenshot(name + (rollback ? '-cpu-rollback' : ''), [
        'form', '#status', ...(output === 'preview' ? [] : ['#download']), ...(output === 'record' ? [] : ['#output'])
      ])
      results.push({ renderer, output, fps, rollback: Boolean(rollback), recovered, ...result })
    }
    const delivered = requests.slice(begin)
    for (const file of ['examples/delivery-demo.mjs', 'examples/procedural.js', 'player.mjs', 'worker.mjs'])
      assert.ok(delivered.includes(assetPath(file)), 'missing fingerprinted delivery asset ' + file)
    if (screenshots) await writeFile(join(screenshots, 'published-delivery.json'), JSON.stringify(results, null, 2) + '\n')
    console.log('PASS published delivery controls: independently selected rendering, preview, recording and rollback')
  }

  async function verifyEmbed() {
    const example = await readFile(join(root, 'freej-live/examples/embed.html'), 'utf8')
    const hosted = origin + base + 'freej-live/'
    const page = example.replace('../embed.mjs?v=' + assets['embed.mjs'], hosted + 'embed.mjs') +
      '<freej-player src="./local.js" width="64" height="32"></freej-player>' +
      '<freej-player src="' + hosted + 'examples/scene.js"></freej-player>'
    const site = createServer((req, res) => {
      if (req.url === '/local.js') res.end('function scene(frame) { return frame.solid(0xff8000ff) }')
      else res.writeHead(200, { 'Content-Type': 'text/html' }).end(page)
    })
    site.listen(0, '127.0.0.1')
    await once(site, 'listening')
    try {
      const url = 'http://127.0.0.1:' + site.address().port + '/'
      await call('Page.navigate', { url })
      await until(() => evaluate(`location.href === ${JSON.stringify(url)} &&
        document.querySelectorAll('freej-player canvas').length === 2 &&
        document.querySelector('freej-player:last-of-type').textContent.includes('same origin')`))
      const pixels = await until(() => evaluate(`(() => {
        const samples = [...document.querySelectorAll('freej-player canvas')].map(c =>
          [c.width, c.height, ...c.getContext('2d').getImageData(c.width/2, c.height/2, 1, 1).data])
        return samples.every(s => s[5]) && samples
      })()`))
      assert.deepEqual(pixels, [[320, 192, 32, 176, 160, 255], [64, 32, 255, 128, 0, 255]])
      const indexed = await evaluate(`(async () => {
        const { renderFreejFrames } = await import(${JSON.stringify(origin + assetPath('player.mjs'))})
        let pixel
        await renderFreejFrames({ url: './local.js' }, { width: 8, height: 8, frames: 1, fps: 25,
          write: bytes => { pixel = Array.from(bytes.slice(0, 4)) } })
        return pixel
      })()`)
      assert.deepEqual(indexed, [255, 128, 0, 255])
      console.log('PASS cross-origin embed: inline and local scenes, remote scene refusal and indexed rendering')
    } finally { site.close() }
  }

  if (hdOnly) await verifyHdPaths()
  else {
  await verifyPublishedDelivery()
  if (!webglRequired) await verifyEmbed()
  if (rendererSelection) {
    const requestStart = requests.length
    const example = 'freej-live/examples/'
    const button = 'button[data-play="inline"]'
    const start = () => evaluate(`document.querySelector(${JSON.stringify(button)}).click()`)
    const status = () => evaluate(`document.querySelector('#inline-status').textContent`)
    const selected = () => until(async () => {
      const current = await status()
      return current && current !== 'Loading' && current
    })
    await visit(example + '?renderer=auto', button)
    await start()
    const autoStatus = await selected()
    assert.match(autoStatus, /^Playing on CPU\./)
    const background = `Array.from(document.querySelector('#inline-output').getContext('2d')
      .getImageData(0,0,1,1).data)`
    assert.deepEqual(await evaluate(background), [20, 29, 42, 255])
    await screenshot('renderer-auto-fallback', ['button[data-play="inline"]', '#inline-status'])
    console.log('PASS browser renderer selection: automatic CPU fallback with a visible diagnostic')
    const auto = await evaluate(`(${exerciseAutomaticSelection})(${JSON.stringify(assetPath('player.mjs'))})`)
    for (const selection of [auto.firstSelection, auto.secondSelection]) {
      assert.equal(selection.selected, 'cpu')
      assert.equal(selection.message, auto.firstSelection.message)
    }
    const fallback = auto.firstSelection.code === 'webgl2-unqualified' ? 0 : 1
    assert.deepEqual(auto.first.frames.map(frame => frame.counts.fallbacks), [fallback, 0],
      'each failed automatic selection must report one fallback, independent of CPU frame count')
    assert.deepEqual(auto.restarted.frames.map(frame => frame.counts.fallbacks), [fallback, 0, fallback, 0])
    assert.equal(auto.first.totals.fallbacks, fallback)
    assert.equal(auto.restarted.totals.fallbacks, 2 * fallback)
    assert.equal(auto.restarted.totals.texture_bytes, 0)
    assert.equal(auto.restarted.totals.upload_bytes, 0)

    await visit(example + '?renderer=webgl2', button)
    // The caller can already own this context. Probing and drawing stay private.
    assert.equal(await evaluate(`Boolean(document.querySelector('#inline-output').getContext('2d'))`), true)
    await evaluate(`(() => {
      const NativeWorker = globalThis.Worker;
      window.rendererReceipts = [];
      globalThis.Worker = class extends NativeWorker {
        constructor(...args) {
          super(...args);
          const receipt = { selection: null, firstFrame: null };
          window.rendererReceipts.push(receipt);
          this.addEventListener('message', ({ data }) => {
            if (data.type === 'renderer') receipt.selection = data;
            if (data.type === 'frame' && !receipt.firstFrame) {
              receipt.firstFrame = { bitmap: data.bitmap instanceof ImageBitmap,
                width: data.bitmap?.width, height: data.bitmap?.height, bytes: data.pixels?.byteLength ?? 0 };
            }
          });
        }
      };
    })()`)
    const original = await evaluate(`document.querySelector('#inline-output').toDataURL()`)
    await start()
    const forcedStatus = await selected()
    const presented = forcedStatus === 'Playing with WebGL 2 presentation'
    if (presented) {
      assert.equal(shaderContract && !breakShader, true, 'disabled WebGL or a broken shader cannot present')
      assert.match(autoStatus, /not qualified/)
      assert.deepEqual(await evaluate(background), [20, 29, 42, 255])
      await screenshot('renderer-webgl2', ['button[data-play="inline"]', '#inline-status'])
      await start()
      assert.equal(await status(), 'Stopped')
      await start()
      assert.equal(await selected(), forcedStatus)
      assert.deepEqual(await evaluate(background), [20, 29, 42, 255])
      console.log('PASS browser renderer selection: real worker WebGL 2 draw and restart on an existing 2D canvas')
    } else {
      assert.equal(await evaluate(`document.querySelector('#inline-output').toDataURL()`), original)
      await screenshot('renderer-webgl2-rejected', ['button[data-play="inline"]', '#inline-status'])
    }
    const receipts = await evaluate('window.rendererReceipts')
    assert.equal(receipts.length, presented ? 2 : 1)
    for (const { selection, firstFrame } of receipts) {
      if (presented) {
        assert.deepEqual(selection, { type: 'renderer', selected: 'webgl2', probeDraws: 1 })
        assert.deepEqual(firstFrame, { bitmap: true, width: 320, height: 192, bytes: 0 })
      } else {
        if (selection) {
          assert.equal(selection.selected, null)
          assert.equal(selection.probeDraws, 0)
          assert.equal(selection.message, forcedStatus)
        }
        assert.equal(firstFrame, null)
      }
    }
    const packageRequests = [...new Set([...requests.slice(requestStart), ...await pageResources()])]
    assert.ok(packageRequests.includes(assetPath('examples/player-example.mjs')), 'missing fingerprinted example entry point')
    // Player and worker dependencies may already be cached by the delivery
    // example on this origin. Worker fetch timings are separate from the page.
    for (const asset of ['player.mjs', 'worker.mjs', 'freej-web.wasm'])
      assert.ok(requests.includes(assetPath(asset)) || packageRequests.includes(assetPath(asset)),
        'missing fingerprinted package request for ' + asset)
    if (screenshots) await writeFile(join(screenshots, 'renderer-selection.json'),
      JSON.stringify({ autoStatus, forcedStatus, receipts, packageRequests, auto }, null, 2) + '\n')
    if (!presented) {
      const code = receipts[0].selection?.code ?? 'worker-unavailable'
      if (webglRequired) {
        await evaluate(`(async () => {
          const { playFreej } = await import(${JSON.stringify(assetPath('player.mjs'))});
          return await new Promise((resolve, reject) => {
            const player = playFreej(document.querySelector('#inline-output'), document.querySelector('#inline'), {
              renderer: 'cpu',
              onError: reject,
              onFrame() {
                player.stop();
                document.querySelector('#inline-status').textContent = 'Recovered with CPU presentation';
                resolve(true);
              }
            });
          });
        })()`)
        assert.deepEqual(await evaluate(background), [20, 29, 42, 255])
        await screenshot('renderer-recovered', ['button[data-play="inline"]', '#inline-status'])
        throw Error('WebGL-required presentation failed [' + code + ']: ' + forcedStatus)
      }
      assert.equal(shaderContract, false)
      assert.equal(code, 'webgl2-unavailable')
      assert.match(autoStatus, /unavailable/)
      console.log('PASS browser renderer selection: disabled WebGL 2 rejects a forced request without presenting')
    }
  }

  await visit('freej-live/examples/', 'button[data-play]')
  const displayURL = assetPath('player.mjs')
  if (webglRequired && !disableWebgl && !breakShader) {
    const evidence = await evaluate(`(${exerciseHdBudget})(${JSON.stringify(assetPath('worker.mjs'))})`)
    assert.equal(evidence.refused.code, 'webgl2-limits')
    assert.equal(evidence.refused.probeDraws, 0)
    assert.equal(evidence.selected.selected, 'webgl2')
    assert.equal(evidence.cpuReady.device, null)
    for (const [[gpu, cpu], expectedFallback] of evidence.frames.map((pair, i) => [pair, Number(i === 1)])) {
      assert.equal(gpu.hash, cpu.hash)
      assert.deepEqual(gpu.bitmap, [1920, 1080])
      assert.equal(gpu.counts.scene_calls, 1)
      assert.equal(gpu.counts.composition_passes, 1 - expectedFallback)
      assert.equal(gpu.counts.fallbacks, expectedFallback)
      assert.equal(gpu.counts.upload_calls, expectedFallback)
      assert(gpu.memory.host.hostPeakBytes <= gpu.memory.host.hostBudgetBytes)
      assert(gpu.memory.device.devicePeakBytes <= gpu.memory.device.deviceBudgetBytes)
    }
    if (screenshots) await writeFile(join(screenshots, 'hd-budget.json'), JSON.stringify(evidence, null, 2) + '\n')
    console.log('PASS HD texture preflight, constrained framebuffer, exact CPU/WebGL 1080p output and bounded graph fallback')
  }
  if (!disableWebgl && !breakShader) {
    const delivery = await evaluate(`(${exerciseIndexedDelivery})(${JSON.stringify(displayURL)},
      ${JSON.stringify(indexedScene(60))},${JSON.stringify(webglRequired ? 'webgl2' : 'cpu')})`)
    for (const mode of delivery.modes) {
      assert.deepEqual(mode.heldRequests, [1])
      assert.deepEqual(mode.requested.map(request => [request.id, request.seconds, request.display, request.ownedPixels]),
        [[1, 0, true, true], [2, 1 / 60, false, true], [3, 2 / 60, true, true], [4, 3 / 60, true, true]])
      assert.deepEqual(mode.received.map(receipt => [receipt.id, receipt.bitmap, receipt.pixels, receipt.displayPixels]),
        [1, 2, 3, 4].map(id => [id, webglRequired && id !== 2, true, !webglRequired && id !== 2]))
      assert.deepEqual(mode.callbacks, [0, 1, 2, 3].flatMap(index =>
        [['present', index, index / 60], ['write', index, index / 60]]))
      assert.deepEqual(mode.logical.map(bytes => bytes.slice(0, 4)), Array(4).fill([255, 98, 31, 255]))
      assert.deepEqual(mode.preview, [mode.logical[0], mode.logical[0], mode.logical[2], mode.logical[3]])
      const { progress } = mode
      assert.equal(progress.status, 'completed')
      assert.deepEqual([progress.completed, progress.displayed, progress.presented, progress.written], [4, 3, 4, 4])
      assert.equal(progress.frameStats.totals.scene_calls, 4)
      assert.equal(progress.frameStats.totals.download_calls, webglRequired ? 3 : 0)
      assert.deepEqual(progress.frameStats.pending, [])
    }
    assert.deepEqual(delivery.modes[0].logical, delivery.modes[1].logical)
    assert.deepEqual(delivery.interrupted.map(({ callbacks, progress }) => [callbacks,
      progress.status, progress.completed, progress.displayed, progress.presented, progress.written]), [
      [[['present', 0], ['write', 0], ['present', 1], ['write', 1], ['present', 2], ['write', 2]], 'failed', 2, 3, 3, 2],
      [[['present', 0], ['write', 0], ['present', 1]], 'aborted', 1, 2, 2, 1]
    ])
    for (const { received, progress } of delivery.interrupted) {
      assert.deepEqual(received.map(frame => frame.id), Array.from({ length: progress.presented }, (_, index) => index + 1))
      assert.deepEqual(progress.frameStats.pending, [])
    }
    assert.deepEqual(delivery.heldAbort.requested, [{ id: 1, seconds: 0, display: false, ownedPixels: true }])
    assert.deepEqual(delivery.heldAbort.received, [{ id: 1, bitmap: false, pixels: true, displayPixels: false }])
    const heldAbort = delivery.heldAbort.progress
    assert.deepEqual([heldAbort.status, heldAbort.completed, heldAbort.displayed, heldAbort.written],
      ['aborted', 1, 0, 1])
    assert.equal(delivery.restarted.completed, 1)
    assert.deepEqual(delivery.restart.received, [{ id: 1, bitmap: webglRequired, pixels: false, displayPixels: !webglRequired }])
    await screenshot('indexed-recording-preview')
    if (screenshots) await writeFile(join(screenshots, 'indexed-delivery.json'), JSON.stringify(delivery, null, 2))
    await evaluate("document.querySelector('#indexed-delivery-fixture').remove()")
    console.log('PASS indexed delivery with gated writes, hidden preview, transfer isolation, failure, abort and restart')
  }
  if (indexedExport) {
    await mkdir(indexedExport, { recursive: true })
    for (const [frames, fps, mode] of [[300, 30, 'live'], [600, 60, 'render']]) {
      const source = indexedScene(fps)
      await writeFile(join(indexedExport, fps + '.js'), source)
      const handle = await open(join(indexedExport, fps + '.rgba'), 'wx')
      indexedSink = { handle, frames, fps, index: 0 }
      try {
        const progress = await evaluate(`(${captureIndexedStream})(${JSON.stringify(displayURL)},
          ${JSON.stringify(indexedExportURL)},${JSON.stringify(source)},${frames},${fps},${JSON.stringify(mode)})`, 90000)
        const { frameStats, status, renderer } = progress
        assert.equal(renderer.selected, 'webgl2')
        assert.equal(status, 'completed')
        assert.deepEqual([progress.completed, progress.displayed, progress.written, indexedSink.index],
          [frames, frames, frames, frames])
        assert.equal(frameStats.totals.scene_calls, frames)
        assert.equal(frameStats.totals.composition_passes, frames * 2)
        assert.equal(frameStats.totals.download_calls, frames)
        assert.equal(frameStats.totals.download_bytes, frames * 320 * 192 * 4)
        assert.equal(frameStats.totals.wasm_output_copy_calls, 0)
        assert.deepEqual(frameStats.pending, [])
        await writeFile(join(indexedExport, fps + '.json'), JSON.stringify(progress, null, 2))
        console.log(`PASS exact indexed ${mode} export: ${frames} GPU preview and owned frames at ${fps} fps`)
      } finally {
        await handle.close()
        indexedSink = null
      }
    }
  }
  if (webglRequired && !disableWebgl && !breakShader) {
    const { captures: observations, portable } =
      await evaluate(`(${exerciseObservation})(${JSON.stringify(displayURL)},(${installRecoveryWorker}))`)
    const receipts = observations.map(({ bitmap, bytes, preview, counts, test, recovery }) =>
      [bitmap, Boolean(bytes), Boolean(preview), counts.scene_calls, counts.composition_passes,
        counts.download_calls, counts.wasm_output_copy_calls, test.readbacks, recovery ?? null])
    assert.deepEqual(receipts, [
      [true, false, false, 1, 2, 0, 0, 0, null],
      [false, true, false, 1, 0, 0, 1, 0, null],
      [true, true, false, 1, 2, 1, 0, 1, null],
      [true, true, false, 1, 0, 0, 1, 1, null],
      [false, true, true, 1, 0, 0, 1, 1, 'webgl2-context-lost']
    ], 'worker output demands must independently select preview and byte observation')
    for (const [index, capture] of observations.entries()) {
      assert.deepEqual(capture.cpuPreview, capture.expected)
      expectTraffic(capture.cpuCounts, { scene_calls: 1, wasm_output_copy_calls: 1, wasm_output_copy_bytes: 256,
        display_copy_calls: 1, display_copy_bytes: 256 })
      if (index > 0) {
        assert.deepEqual(capture.bytes, capture.expected)
        assert.deepEqual(capture.afterPreviewTransfer, capture.expected)
      }
      if (index > 1) assert.deepEqual(capture.retained, observations[1].expected)
      if (capture.preview) assert.deepEqual(capture.preview, capture.expected)
    }
    assert.equal(observations[2].counts.download_bytes, 256)
    assert.equal(observations[4].counts.display_copy_bytes, 256)
    assert.equal(portable.bitmap, true)
    assert.deepEqual(portable.pixels, observations[0].expected)
    assert.equal(portable.counts.composition_passes, 2)
    assert.equal(portable.counts.download_calls, 0)
    assert.equal(portable.counts.wasm_output_copy_calls, 1)
    assert.equal(portable.test.readbacks, 0)
    if (screenshots) await writeFile(join(screenshots, 'frame-observations.json'),
      JSON.stringify({ observations, portable }, null, 2))
    console.log('PASS worker output demands: preview only, write only, exact combined observation, short chain and context loss')
    if (!viewport) {
      const args = [displayURL, indexedScene(30)].map(value => JSON.stringify(value))
      const rollback = await evaluate(`(${exerciseIndexedRollback})(${args[0]},(${installRecoveryWorker}),${args[1]})`)
      const { cases, frames, fps } = rollback
      assert.equal(cases.length, 10)
      assert.equal(frames, 6)
      const ticks = Array.from({ length: frames }, (_, i) => i / fps)
      const expectedCallbacks = ticks.flatMap((time, index) => [['present', index, time], ['write', index, time]])
      const expectedRequests = ticks.map((time, index) => [index + 1, time, { display: true, ownedPixels: true }])
      const codes = { allocation: 'webgl2-allocation', 'draw-error': 'webgl2-draw',
        'before-publication': 'webgl2-context-lost' }
      for (const row of cases) {
        const reference = cases.find(item => item.mode === row.mode && item.renderer === 'cpu')
        assert.deepEqual(row.requests, expectedRequests)
        assert.deepEqual(row.callbacks, expectedCallbacks)
        assert.deepEqual(row.recording, reference.recording)
        assert.deepEqual(row.preview, reference.recording)
        assert.equal(new Set(row.recording.map(pixels => sha256(Buffer.from(pixels)))).size, frames)
        assert.deepEqual(row.heldRequests, [1])
        assert.equal(row.staleClosed, 1)
        assert.equal(row.progress.status, 'completed')
        for (const output of ['completed', 'displayed', 'presented', 'written'])
          assert.equal(row.progress[output], frames)
        assert.equal(row.receipts.length, frames)
        for (const [index, receipt] of row.receipts.entries()) {
          assert.equal(receipt.frame, index + 1)
          assert.equal(receipt.sceneCalls, 1)
          assert.ok(receipt.textures <= 8 * 8 * 4 * 6)
          assert.ok(receipt.allocations <= 12)
        }
        if (row.fault) {
          assert.equal(row.receipts[0].code, codes[row.fault], row.fault)
          assert.equal(row.receipts[0].fallbacks, 1)
        } else {
          assert.ok(row.receipts.every(receipt => receipt.fallbacks === 0))
          assert.equal(row.progress.renderer.selected, row.renderer === 'auto' ? 'cpu' : row.renderer)
          assert.equal(row.receipts.some(receipt => receipt.drawPasses > 0), row.renderer === 'webgl2')
        }
        row.recordingSha256 = sha256(Buffer.concat(row.recording.map(pixels => Buffer.from(pixels))))
      }
      if (screenshots) await writeFile(join(screenshots, 'indexed-rollback.json'), JSON.stringify(rollback, null, 2) + '\n')
      console.log('PASS indexed rollback: ten render/live streams preserve the input sequence and both callbacks during faults, stale delivery and a held writer')
    }

  }
  if (webglRequired) {
    const motion = Array.from({ length: 20 }, (_, i) => ({
      x: i % 7 - 3, y: i % 5 - 2, width: i === 19 ? 0 : 4 + i % 5, height: 5 + i % 4,
      rotate: (i % 4) * 90, flipX: Boolean(i & 4), flipY: Boolean(i & 8),
      opacity: i % 3 ? 255 : 128, crop: [1, 0, 7, 7]
    }))
    const { held: evidence, moving } = await evaluate(`(${exerciseSvgRetention})(${JSON.stringify(assetPath('worker.mjs'))},${JSON.stringify(motion)})`)
    if (screenshots) {
      await writeFile(join(screenshots, 'svg-retention.json'), JSON.stringify(evidence) + '\n')
      await writeFile(join(screenshots, 'svg-motion.json'), JSON.stringify({ motion, moving }) + '\n')
    }
    assert.deepEqual(evidence.map(({ width, height, frames }) => [width, height, frames.length]), [[8, 8, 304], [16, 8, 5]])
    for (const { frames, probe, closed, calls, loss } of evidence) {
      let actualUploads = probe.uploads
      for (const frame of frames) {
        const fresh = Number([0, 2, 3].includes(frame.seconds))
        actualUploads += fresh
        assert.equal(frame.calls.uploads, actualUploads,
          'actual SVG transfer for this asset instance and raster at tick ' + frame.seconds)
        assert.deepEqual(frame.counts, [fresh, fresh, fresh, 1])
        assert.deepEqual(frame.pixel, frame.seconds === 3 ? [224, 96, 32, 255] : [32, 64, 96, 255])
        assert.equal(frame.calls.reads, 0)
        assert.equal(frame.resources.pendingFence, false)
      }
      if (loss) {
        assert.equal(loss.cpu.recovery.code, 'webgl2-context-lost')
        assert.equal(loss.cpu.resources.textureBytes, 0)
        assert.equal(loss.cpu.calls.uploads, actualUploads)
        assert.equal(loss.gpu.calls.uploads, actualUploads + 1)
        for (const recovered of [loss.cpu, loss.gpu]) {
          assert.deepEqual(recovered.pixel, [32, 64, 96, 255])
          assert.equal(recovered.counts.svg_rasters, 0)
          assert.equal(recovered.counts.svg_unpacks, 0)
          assert.equal(recovered.counts.scene_calls, 1)
        }
      }
      assert.equal(calls.draws - probe.draws, (frames.length + Number(Boolean(loss))) * 2)
      assert.equal(calls.created, calls.deleted)
      assert.equal(closed.textureBytes, 0)
    }
    console.log('PASS SVG raster identity: 300 hold frames, shared placements, distinct identical assets, recolor and closed texture pools')
    const closest = (at, extent) => Array.from({ length: 8 }, (_, position) => ({
      position, distance: Math.abs((2 * position + 1) * extent - (2 * at + 1) * 8)
    })).sort((a, b) => a.distance - b.distance || b.position - a.position)[0].position
    for (const [i, frame] of moving.frames.entries()) {
      const box = motion[i]
      const oriented = []
      for (let sy = 0; sy < 8; sy++) for (let sx = 0; sx < 8; sx++) {
        let u = box.flipX ? 7 - sx : sx, v = box.flipY ? 7 - sy : sy
        for (let angle = 0; angle < box.rotate; angle += 90) [u, v] = [7 - v, u]
        oriented[v * 8 + u] = sx < 4 ? [32, 64, 96, box.opacity]
          : sy >= 6 ? [0, 0, 0, 0] : i < 16 ? [224, 96, 32, box.opacity] : [224, 99, 224, box.opacity]
      }
      const reference = []
      for (let y = 0; y < 8; y++) for (let x = 0; x < 8; x++) {
        const inside = x >= 1 && x < 7 && y < 7 && x >= box.x && x < box.x + box.width &&
          y >= box.y && y < box.y + box.height
        reference.push(...(inside ? oriented[8 * closest(y - box.y, box.height) + closest(x - box.x, box.width)] : [0, 0, 0, 0]))
      }
      assert.deepEqual(frame.raw, reference, 'SVG logical pixels at motion tick ' + i)
      const fresh = Number(i === 0 || i === 16)
      assert.deepEqual(frame.counts, [fresh, fresh, fresh, 0])
      assert.equal(frame.placements, 1)
      assert.equal(frame.calls.uploads, moving.probe.uploads + (i >= 16 ? 2 : 1))
      assert.equal(frame.calls.reads, i + 1)
    }
    assert.equal(moving.calls.draws - moving.probe.draws, 2 * motion.length)
    console.log('PASS SVG WebGL motion: 20 exact logical frames, all quarter turns, both flips, clips, opacity, ties and singular width')
  }
  const displayEvidence = webglRequired ?
    await evaluate(`(${exerciseWorkerDisplay})(${JSON.stringify(displayURL)},${JSON.stringify(assetPath('examples/scene.js'))})`) : null
  if (displayEvidence) {
    const evidence = displayEvidence
    if (screenshots) await writeFile(join(screenshots, 'renderer-display.json'), JSON.stringify(evidence, null, 2) + '\n')
    assert.deepEqual(evidence.snapshots.map(({ size }) => size), [8, 1024])
    for (const { size, cpu, gpu, frames } of evidence.snapshots) {
      assert.deepEqual(cpu.logical, [size, size])
      assert.deepEqual(gpu.logical, cpu.logical)
      assert.deepEqual(gpu.css, [120, 120])
      assert.deepEqual(gpu.after, gpu.before)
      assert.equal(gpu.status.selected, 'webgl2')
      assert.equal(gpu.status.opaqueBrowserCopies, 'unknown')
      assert.equal(gpu.stats.route, 'webgl2-presentation-worker')
      assert.equal(cpu.stats.route, 'canvas2d-cpu-worker')
      const bytes = size * size * 4
      assert.equal(frames[1].gl.compositionDraws, 1, 'the worker must draw the over pass into a texture')
      assert.equal(gpu.stats.totals.texture_bytes, 2 * bytes, 'logical scene texture storage is charged once per allocation')
      assert.equal(gpu.stats.totals.texture_peak_bytes, 2 * bytes)
      assert.equal(gpu.stats.totals.upload_bytes, bytes * 3)
      assert.equal(frames.length, 3)
      for (const [index, frame] of frames.entries()) {
        assert.equal(frame.gl.upload.wasmView, true, 'upload must point into the live WASM memory')
        assert.deepEqual(frame.difference, null, 'transparent surface pixels at ' + size + ', frame ' + index)
        assert.deepEqual(frame.opaqueDifference, null, 'pixels over opaque background at ' + size + ', frame ' + index)
        assert.equal(frame.gl.upload.bytes, bytes)
        assert.equal(frame.gl.uploads, index + 2)
        assert.equal(frame.gl.draws, index + 2 + Number(index >= 1))
        assert.equal(frame.gl.compositionDraws, Number(index >= 1))
        assert.equal(frame.gl.shaderCompiles, 4)
        assert.equal(frame.gl.links, 2)
        assert.equal(frame.gl.allocations, 2 + Number(index >= 1))
        assert.equal(frame.gl.readbacks, 0)
        assert.equal(frame.gl.fences, index + 1, 'the worker fences the complete draw before acquiring the bitmap')
        assert.equal(frame.gl.releasedFences, index + 1, 'the worker retires the fence before transferring ownership')
        assert.equal(frame.gl.feedback, 0)
        assert.equal(frame.gl.integerTargets, true)
        assert.equal(frame.gl.graphFrames, index + 1)
        assert.equal(frame.gl.materializations, 0)
        assert.deepEqual(frame.gl.graph, { version: 11, nodes: index === 0 ? 1 : 2 })
        expectTraffic(gpu.stats.frames[index].counts, {
          scene_calls: 1, plugin_updates: Number(index === 2), upload_calls: 1, upload_bytes: bytes, draw_passes: index === 1 ? 2 : 1,
          composition_passes: Number(index === 1), texture_bytes: index <= 1 ? bytes : 0,
          texture_peak_bytes: (index === 0 ? 1 : 2) * bytes,
          worker_transfer_calls: 1, present_calls: 1, present_bytes: bytes
        })
        expectTraffic(cpu.stats.frames[index].counts, {
          scene_calls: 1, plugin_updates: Number(index === 2), wasm_output_copy_calls: 1, wasm_output_copy_bytes: bytes,
          worker_transfer_calls: 1, worker_transfer_bytes: bytes, present_calls: 1, present_bytes: bytes
        })
      }
      assert.deepEqual(frames[1].markers.slice(0, 4), [
        [255, 0, 0, 255], [0, 255, 0, 255], [0, 0, 255, 255], [255, 255, 0, 255]
      ])
      assert.equal(frames[1].markers[4][3], 127)
      assert.deepEqual(frames[1].markers[5], [0, 0, 0, 0])
      assert.deepEqual(frames[2].gl.upload.firstPixel, [170, 112, 24, 0])
      assert.deepEqual(frames[2].markers, Array(6).fill([0, 0, 0, 0]))
    }
    console.log('PASS browser worker integer frame graph, no CPU materialization, exact display pixels at 8 and 1024')
    const fixtures = [
      [evidence.demos.original, [3, 4, 4], 1, [2, 1, 1], [3, 4, 4], [1, 1, 1]],
      [evidence.demos.chain, [4, 5, 5], 2, [2, 1, 1], [4, 5, 5], [1, 1, 1]],
      [evidence.mixed, [6, 6, 6], 3, [3, 1, 1], [6, 6, 6], [1, 1, 1]],
      [evidence.linear, [8, 8, 8], 5, [3, 0, 0], [5, 5, 5], [1, 1, 1]]
    ]
    for (const [fixture, expectedNodes, passes, uploadsByFrame, slots, pluginUpdates] of fixtures) {
      const bytes = fixture.size ** 2 * 4
      let totalUploads = 1 // Renderer probe.
      assert.equal(fixture.gpu.stats.totals.composition_passes, passes * 3)
      assert.equal(fixture.gpu.stats.totals.texture_bytes, slots.at(-1) * bytes)
      assert.equal(fixture.gpu.stats.totals.texture_peak_bytes, slots.at(-1) * bytes)
      for (const [index, frame] of fixture.frames.entries()) {
        assert.deepEqual(frame.difference, null)
        assert.deepEqual(frame.opaqueDifference, null)
        assert.deepEqual(frame.gl.graph, { version: 11, nodes: expectedNodes[index] })
        assert.equal(frame.gl.graphFrames, index + 1)
        assert.equal(frame.gl.materializations, 0)
        assert.equal(frame.gl.readbacks, 0)
        assert.equal(frame.gl.feedback, 0)
        const auditedDemo = fixture === evidence.demos.original || fixture === evidence.demos.chain
        const spatial = Number(auditedDemo && index > 0)
        assert.equal(frame.gl.compositionDraws, passes * (index + 1) + (auditedDemo ? index : 0))
        const uploads = uploadsByFrame[index]
        totalUploads += uploads
        assert.equal(frame.gl.uploads, totalUploads)
        assert.equal(frame.gl.allocations, 1 + slots[index], 'actual textures including the renderer probe')
        expectTraffic(fixture.gpu.stats.frames[index].counts, {
          scene_calls: 1, plugin_updates: pluginUpdates[index], upload_calls: uploads, upload_bytes: uploads * bytes,
          svg_rasters: Number(fixture === evidence.mixed), svg_unpacks: Number(fixture === evidence.mixed),
          composition_passes: passes, spatial_passes: spatial, draw_passes: passes + spatial + 1,
          texture_bytes: (slots[index] - (slots[index - 1] ?? 0)) * bytes, texture_peak_bytes: slots[index] * bytes,
          worker_transfer_calls: 1, present_calls: 1, present_bytes: bytes
        })
      }
    }
    console.log('PASS packaged demo with audited invert0r and a mixed SVG/vector/filter branch'
      + ' match CPU display with no intermediate or final downloads')
    console.log('PASS worker executes four explicit LINEAR operations followed by frame.over with exact CPU display')
    const { pixel, gl: fallbackGL, counts } = evidence.fallback
    assert.deepEqual(pixel, [18, 52, 7, 255])
    assert.equal(fallbackGL.graphFrames, 1)
    assert.equal(fallbackGL.materializations, 1)
    assert.equal(fallbackGL.compositionDraws, 0)
    assert.equal(fallbackGL.uploads, 2, 'probing and CPU fallback upload once each')
    assert.equal(fallbackGL.allocations, 2, 'budget rejection does not grow the graph pool')
    assert.equal(fallbackGL.readbacks, 0)
    const bytes = 1024 ** 2 * 4
    expectTraffic(counts, { scene_calls: 1, upload_calls: 1, upload_bytes: bytes, draw_passes: 1,
      texture_bytes: bytes, texture_peak_bytes: bytes, fallbacks: 1,
      worker_transfer_calls: 1, present_calls: 1, present_bytes: bytes })
    console.log('PASS composition budget fallback materializes once before any graph work')
  }
  if (displayEvidence) {
    const { playback, failed, rejected, bitmaps } = displayEvidence
    assert.equal(playback.firstHeld, 1)
    assert.equal(playback.secondHeld, 1)
    assert.equal(playback.afterPause.frames, 0)
    assert.deepEqual(playback.afterPause.pixel, [0, 0, 0, 0])
    assert.equal(playback.afterPause.closed, true)
    assert.equal(playback.afterPause.latest.outcome, 'dropped')
    assert.equal(playback.afterPause.latest.counts.scene_calls, 1)
    assert.equal(playback.afterPause.latest.counts.texture_bytes, 256)
    assert.equal(playback.afterPause.latest.counts.present_calls, 0)
    assert.deepEqual(playback.resumed, [255, 0, 0, 255])
    assert.deepEqual(playback.afterStop.pixel, [24, 41, 64, 255])
    assert.equal(playback.afterStop.latest.outcome, 'cancelled')
    assert.equal(playback.afterStop.frames, 1)
    assert.equal(playback.afterStop.oldClosed, true)
    assert.equal(playback.afterStop.oldWorkerTerminated, true)
    assert.deepEqual(playback.replay,
      { pixel: [255, 0, 255, 255], seconds: 0, textureBytes: 256, totalTextureBytes: 768 })
    assert.equal(playback.loop.length, 12)
    assert.ok(playback.loop.every(seconds => 0 <= seconds && seconds < 0.11))
    assert.ok(playback.loop.some((seconds, index, times) => index > 0 && seconds < times[index - 1]))
    assert.ok(bitmaps.total >= 20)
    assert.equal(bitmaps.unclosed, 0)
    assert.deepEqual({ ...failed, stats: undefined }, { code: 'canvas-present', cause: 'injected 2D presentation failure',
      frames: 0, stats: undefined, closed: true, workerTerminated: true })
    assert.equal(failed.stats.latest.outcome, 'failed')
    assert.equal(failed.stats.latest.counts.scene_calls, 1)
    assert.equal(failed.stats.latest.counts.present_calls, 0)
    console.log('PASS browser worker bitmap cleanup after pause, stop, replacement, replay, loop and presentation failure')
    assert.match(rejected.message, /Invalid WASI frame graph descriptor/)
    assert.equal(rejected.frames, 0)
    assert.deepEqual(rejected.pixel, [0, 0, 0, 0])
    assert.equal(rejected.gl.graphFrames, 1)
    assert.equal(rejected.gl.materializations, 0)
    assert.equal(rejected.gl.uploads, 1, 'only the renderer selection probe uploads')
    assert.equal(rejected.gl.draws, 1, 'only the renderer selection probe draws')
    assert.equal(rejected.stats.latest.outcome, 'failed')
    assert.equal(rejected.stats.latest.counts.scene_calls, 1)
    assert.equal(rejected.stats.latest.counts.present_calls, 0)
    await evaluate(`document.querySelector('#invalid-frame-graph').scrollIntoView()`)
    await screenshot('invalid-frame-graph')
    await evaluate(`document.querySelector('#invalid-frame-graph').remove()`)
    console.log('PASS browser rejected a malformed frame graph before frame upload, draw or pixel publication')
  }
  if (shaderContract) {
    const bytes = await readFile(new URL('../../../tests/gpu/shader-checker.json', import.meta.url))
    const fixtures = JSON.parse(bytes)
    const path = assetPath('shader-operations.mjs')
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
  if (webglRequired) {
    const raw = Boolean(screenshots && !viewport)
    const evidence = await evaluate(`(${exerciseIntegerComposition})(${JSON.stringify(composeFixture)},${JSON.stringify(quantizedFixture)},${raw})`)
    assert.match(evidence.renderer, /SwiftShader/i)
    assert.deepEqual(evidence.uploaded, [1, 2])
    assert.deepEqual(evidence.captures.map(({ name }) => name), ['zero', 'one', 'below-half', 'half',
      'above-half', 'branched-chain'])
    for (const [index, capture] of evidence.captures.entries()) {
      assert.deepEqual(capture.mismatch, null, capture.name + ' must match the independent CPU oracle')
      assert.equal(capture.bytes, 256 ** 2 * 4)
      assert.equal(capture.counts.upload_calls, 2)
      assert.equal(capture.counts.upload_bytes, 2 * capture.bytes)
      assert.equal(capture.counts.composition_passes, index === 5 ? 3 : 1)
      assert.equal(capture.counts.draw_passes, capture.counts.composition_passes)
      assert.equal(capture.counts.texture_peak_bytes, 3 * capture.bytes)
      assert.equal(capture.counts.texture_bytes, index === 0 ? 2 * capture.bytes : 0)
      if (raw) {
        const bytes = Buffer.from(capture.raw, 'base64')
        assert.equal(sha256(bytes), capture.sha256)
        await writeFile(join(screenshots, 'compose-' + capture.name + '.bgra'), bytes)
        delete capture.raw
      }
    }
    assert.ok(evidence.control.firstMismatch, 'float32 opacity mutation must alter pixels')
    assert.deepEqual([evidence.control.expected, evidence.control.actual], [127, 128])
    if (screenshots) await writeFile(join(screenshots, 'composition-fixtures.json'), JSON.stringify(evidence, null, 2) + '\n')
    console.log('PASS integer texture composition: 5 × 65,536 alpha pairs, hidden RGB, branched chain and float32 detecting control')
    const linear = await evaluate(`(${exerciseLinearBlends})(${JSON.stringify(composeFixture)},${JSON.stringify(reversedBlendFixture)},${raw})`)
    const modes = ['add', 'subtract', 'difference', 'multiply']
    const variants = ['full', 'half', 'zero', 'swapped', 'aliased']
    assert.deepEqual(linear.captures.map(capture => [capture.mode, capture.fixture]),
      modes.flatMap(mode => variants.map(fixture => [mode, fixture])))
    for (const capture of linear.captures) {
      assert.deepEqual(capture.mismatch, null, capture.mode + '/' + capture.fixture)
      const uploads = capture.fixture === 'aliased' ? 1 : 2
      assert.equal(capture.counts.upload_calls, uploads)
      assert.equal(capture.counts.upload_bytes, uploads * capture.bytes)
      assert.equal(capture.counts.composition_passes, 1)
      assert.equal(capture.counts.texture_peak_bytes, (uploads + 1) * capture.bytes)
      if (raw) {
        const bytes = Buffer.from(capture.raw, 'base64')
        assert.equal(sha256(bytes), capture.sha256)
        await writeFile(join(screenshots, 'blend-' + capture.mode + '-' + capture.fixture + '.rgba'), bytes)
        delete capture.raw
      }
    }
    assert.ok(linear.reversedControl, 'reversing source and destination must alter subtract pixels')
    if (screenshots) await writeFile(join(screenshots, 'linear-blend-fixtures.json'), JSON.stringify(linear, null, 2) + '\n')
    console.log('PASS four integer blend modes: 20 RGBA fixtures and reversed-subtraction detecting control')
    const colors = await evaluate(`(${exerciseIntegerColor})(${JSON.stringify(composeFixture)},
      ${JSON.stringify(channelColorFixture)}, ${JSON.stringify(thresholdColorFixture)}, ${raw})`)
    assert.equal(colors.captures.length, 135)
    const rawColor = []
    for (const { bytes, counts, mismatch, raw: rgba, ...fixture } of colors.captures) {
      assert.equal(mismatch, null, JSON.stringify(fixture))
      assert.equal(counts.color_passes, 1)
      assert.equal(counts.composition_passes, 0)
      assert.equal(counts.draw_passes, 1)
      assert.equal(counts.upload_calls, 1)
      assert.equal(counts.upload_bytes, bytes)
      assert.equal(counts.download_calls, 1)
      assert.equal(counts.download_bytes, bytes)
      if (raw) {
        const pixels = Buffer.from(rgba, 'base64')
        assert.equal(pixels.length, bytes)
        rawColor.push(pixels)
      }
    }
    assert.deepEqual(colors.controls.map(({ mutation }) => mutation), ['channel-order', 'threshold'])
    for (const control of colors.controls) assert.ok(control.mismatch, 'color mutation must fail: ' + control.mutation)
    assert.deepEqual(colors.chains.map(({ length }) => length), [1, 3, 8, 9])
    assert.notEqual(colors.chains[2].fused.rgba, colors.chains[3].fused.rgba,
      'the ninth operation must change offscreen shader pixels')
    for (const { length, fused, unfused, oracle } of colors.chains) {
      assert.equal(fused.rgba, unfused.rgba, 'exact fused versus forced-unfused RGBA')
      assert.equal(fused.rgba, oracle, 'exact color chain versus byte-by-byte scalar evaluation')
      for (const [result, draws] of [[fused, Math.ceil(length / 8)], [unfused, length]]) {
        assert.equal(result.planned, draws)
        assert.equal(result.counts.draw_passes, draws)
        assert.equal(result.counts.color_passes, draws)
        assert.equal(result.counts.download_calls, 1)
        assert.equal(result.counts.upload_calls, 1)
      }
    }
    if (screenshots) {
      if (raw) await writeFile(join(screenshots, 'color-native-parity.rgba'), Buffer.concat(rawColor))
      const receipts = colors.captures.map(({ raw: _raw, ...capture }) => capture)
      await writeFile(join(screenshots, 'color-shader-fixtures.json'), JSON.stringify({
        receipts, controls: colors.controls, chains: colors.chains,
        rgbaSha256: raw ? sha256(Buffer.concat(rawColor)) : undefined
      }, null, 2) + '\n')
    }
    console.log('PASS WebGL 2 color shader: 135 exact RGBA fixtures with channel-order and threshold detecting controls')
    if (!viewport) {
      const pool = await evaluate(`(${exerciseTexturePool})(${JSON.stringify(composeFixture)})`)
      assert.equal(pool.frames.length, 270)
      assert.equal(pool.remaining, 0)
      for (const { frame, counts, actual, uploads } of pool.frames) {
        assert.equal(uploads, Number([0, 90, 180].includes(frame)), 'immutable source upload at frame ' + frame)
        assert.equal(counts.upload_calls, uploads)
        assert.equal(counts.draw_passes, 1)
        assert.equal(counts.download_calls, 1)
        assert.equal(counts.texture_peak_bytes, actual)
        assert.equal(actual, frame < 180 ? pool.budget : pool.budget / 4)
      }
      assert.deepEqual(pool.presentation.map(row => row.uploads), [1, 0, 1])
      for (const { counts, uploads } of pool.presentation) assert.equal(counts.upload_calls, uploads)
      assert.equal(pool.pressure.length, 3)
      for (const { counts, actual, uploads } of pool.pressure) {
        assert.equal(counts.draw_passes, 3)
        assert.equal(uploads, 2)
        assert.equal(counts.upload_calls, uploads)
        assert.equal(counts.texture_peak_bytes, actual)
        assert.equal(actual, pool.tightBudget)
      }
      if (screenshots) await writeFile(join(screenshots, 'texture-pool.json'), JSON.stringify(pool, null, 2) + '\n')
      console.log('PASS bounded WebGL texture pool: 270 exact frames, three uploads, resize and measured allocation bytes')
      const cacheScene = `
        let calls = 0;
        function scene(frame) {
          const { name, frameId } = frame.pointerEvents[0];
          if (++calls !== frameId) throw Error('source cache fixture ran twice');
          const reverse = name === 'alternating' && frameId % 2 === 0;
          const aColor = 0x7512ffaa;
          const bColor = 0x32449874 + (name === 'motion' ? 1280 * frameId : 0);
          const first = frame.vector(g => g.clear(reverse ? bColor : aColor));
          const second = frame.vector(g => g.clear(reverse ? aColor : bColor));
          const a = reverse ? second : first, b = reverse ? first : second;
          const grade = layer => frame.color('native:brightness', layer, { amount: .15 });
          if (name === 'spatial' || name === 'alternating') return frame.blur(frame.over(a, b, .5), 1);
          return frame.over(grade(a), name === 'two' ? grade(b) : b, .5);
        }`
      const cacheCases = {}
      for (const [name, textures] of [['spatial', 5], ['two', 5], ['motion', 4], ['alternating', 5]]) {
        const fixtures = Array.from({ length: 6 }, () => ({ name }))
        const options = { extents: [[8, 8]], displayFixture: { name }, holdFence: false }
        const captures = {}
        for (const renderer of ['cpu', 'webgl2']) {
          const args = [renderer, cacheScene, fixtures, options].map(value => JSON.stringify(value)).join(',')
          const [row] = await evaluate(`(${exerciseWorkerSpatial})(${JSON.stringify(assetPath('player.mjs'))},(${installRecoveryWorker}),${args})`)
          captures[renderer] = row.captures
        }
        const hashes = new Set()
        for (const [i, capture] of captures.webgl2.entries()) {
          hashes.add(capture.rgba)
          assert.equal(capture.rgba, captures.cpu[i].rgba, name + ' retained source pixels')
          const uploads = i === 0 ? 2 : Number(name === 'motion')
          assert.equal(capture.actual.frameUploads, uploads, name + ' actual source uploads')
          assert.equal(capture.counts.upload_calls, uploads)
          assert.equal(capture.counts.upload_bytes, uploads * 8 * 8 * 4)
          assert.equal(capture.resources.textureBytes, capture.actual.textures * 8 * 8 * 4)
          assert.equal(capture.actual.textures, textures)
          assert.equal(capture.counts.texture_peak_bytes, capture.resources.textureBytes)
          assert.equal(capture.counts.scene_calls, 1)
          assert.equal(capture.counts.fallbacks, 0, name + ' frame ' + i + ': ' + JSON.stringify(capture.recovery))
        }
        assert.equal(hashes.size, name === 'motion' ? 6 : 1)
        cacheCases[name] = captures
      }
      if (screenshots) await writeFile(join(screenshots, 'interleaved-source-cache.json'), JSON.stringify(cacheCases, null, 2) + '\n')
      console.log('PASS shipped WebGL worker retains both sources through scratch draws, reordered inputs and a changing peer')
    }
    if (!viewport) {
      const transitions = await evaluate(`(${exerciseIntegerTransitions})(${JSON.stringify(composeFixture)},
        ${JSON.stringify(reversedMatteFixture)})`)
      assert.equal(transitions.captures.length, 432)
      for (const {mismatch, counts, kind, bytes} of transitions.captures) {
        assert.equal(mismatch, -1)
        const inputs = kind === 5 ? 3 : 2
        assert.equal(counts.upload_calls, inputs)
        assert.equal(counts.upload_bytes, inputs * bytes)
        assert.equal(counts.draw_passes, 1)
        assert.equal(counts.transition_passes, 1)
        assert.equal(counts.composition_passes, 0)
        assert.equal(counts.color_passes, 0)
        assert.equal(counts.download_calls, 1)
        assert.equal(counts.download_bytes, bytes)
        assert.ok(counts.texture_peak_bytes >= (inputs + 1) * bytes && counts.texture_peak_bytes <= 4 * bytes)
      }
      assert.equal(transitions.repeated.error, undefined)
      assert.equal(transitions.repeated.mismatch, -1)
      assert.equal(transitions.repeated.counts.upload_calls, 1)
      assert.equal(transitions.repeated.counts.transition_passes, 1)
      assert.equal(transitions.missing.error.code, 'webgl2-bindings')
      assert.equal(transitions.unboundUniform.error.code, 'webgl2-shader')
      for (const issue of [transitions.missing, transitions.unboundUniform]) {
        assert.equal(issue.counts.draw_passes, 0)
        assert.equal(issue.counts.download_calls, 0)
      }
      assert.ok(transitions.reversedChannels >= 0, 'swapped matte channels must alter pixels')
      const rgba = Buffer.from(transitions.raw, 'base64')
      assert.equal(rgba.length, 197568)
      if (screenshots) {
        await writeFile(join(screenshots, 'transition-native-parity.rgba'), rgba)
        delete transitions.raw
        await writeFile(join(screenshots, 'transition-shader-fixtures.json'), JSON.stringify({
          ...transitions, rgbaSha256: sha256(rgba)
        }, null, 2) + '\n')
      }
      console.log('PASS WebGL 2 transition shader: 432 exact RGBA fixtures, alias, missing bindings and matte channel control')
    }
    const recovery = await evaluate(`(${exerciseRecovery})(${JSON.stringify(displayURL)},(${installRecoveryWorker}))`)
    assert.equal(recovery.supported, true, 'the software WebGL lane must exercise real WEBGL_lose_context')
    assert.deepEqual(recovery.selections.map(({ selected, code }) => [selected, code ?? null]), [
      ['webgl2', null], ['webgl2', null], [null, 'webgl2-limits'], ['cpu', 'webgl2-limits']
    ])
    assert.deepEqual(recovery.frames.map(({ fault }) => fault), [
      'before-upload', 'between-passes', 'before-publication', 'draw-error', 'fence-timeout'
    ])
    let earlierDrainFrames = 0
    for (const [index, { fault, recovered, restored, heldDrain, drain }] of recovery.frames.entries()) {
      assert.equal(recovered.counts.scene_calls, 1)
      assert.equal(recovered.counts.plugin_updates, 1)
      assert.equal(recovered.counts.wasm_output_copy_calls, 1)
      assert.equal(recovered.counts.download_calls, 0)
      assert.equal(recovered.counts.fallbacks, 1)
      const retires = fault === 'draw-error' || fault === 'fence-timeout'
      assert.equal(recovered.resources.textureBytes, retires ? 6 * 8 * 8 * 4 : 0)
      assert.equal(recovered.resources.textureBytes, recovered.test.textures * 8 * 8 * 4)
      assert.equal(recovered.resources.pendingFence, false)
      assert.equal(recovered.resources.retiredFence, retires)
      assert.equal(recovered.test.evaluations, 2 * (index + 1) + earlierDrainFrames)
      assert.equal(recovered.test.materializations, index + 1 + earlierDrainFrames)
      assert.equal(recovered.test.transferReservations, index + 1 + earlierDrainFrames)
      assert.equal(recovered.test.fences, Number(retires))
      assert.equal(restored.counts.scene_calls, 1)
      assert.equal(restored.counts.wasm_output_copy_calls, 0)
      assert.equal(restored.counts.download_calls, 0)
      assert.equal(restored.counts.composition_passes, 2)
      assert.equal(restored.counts.color_passes, 2)
      assert.equal(restored.counts.transition_passes, 1)
      assert.equal(restored.counts.draw_passes, 6)
      assert.equal(restored.counts.upload_calls, 3)
      assert.equal(restored.resources.epoch, recovered.resources.epoch)
      assert.equal(restored.resources.textureBytes, 6 * 8 * 8 * 4)
      assert.equal(restored.resources.textureBytes, restored.test.textures * 8 * 8 * 4)
      assert.equal(restored.resources.pendingFence, false)
      assert.equal(restored.resources.retiredFence, false)
      assert.equal(restored.test.materializations, index + 1 + earlierDrainFrames + heldDrain.length)
      assert.equal(restored.test.transferReservations, index + 2 + earlierDrainFrames + heldDrain.length)
      if (fault === 'before-upload') assert.equal(recovered.counts.draw_passes, 0)
      if (fault === 'between-passes') {
        assert.equal(recovered.counts.composition_passes, 0)
        assert.equal(recovered.counts.color_passes, 1)
      }
      if (fault === 'before-publication') {
        assert.equal(recovered.counts.draw_passes, 6)
        assert.equal(recovered.test.closedBitmaps, 2, 'the rejected bitmap is closed in its producing worker')
      }
      if (fault === 'fence-timeout') assert.ok(recovered.test.waits > 1)
      assert.equal(heldDrain.length, fault === 'fence-timeout' ? 4 : Number(fault === 'draw-error'))
      if (retires) {
        assert.equal(drain.signalCount, 1)
        for (const point of heldDrain) {
          assert.equal(point.counts.scene_calls, 1)
          assert.equal(point.counts.plugin_updates, 1)
          assert.equal(point.counts.draw_passes, 0)
          assert.equal(point.counts.upload_calls, 0)
          assert.equal(point.counts.fallbacks, 1)
          assert.equal(point.test.allocations, recovered.test.allocations)
          assert.deepEqual(point.resources, recovered.resources)
        }
      }
      earlierDrainFrames += heldDrain.length
    }
    const isolated = recovery.frames[0].isolated
    assert.equal(isolated.recovery, undefined)
    assert.equal(isolated.evaluations, 1)
    assert.equal(isolated.resources.epoch, 1)
    assert.deepEqual(recovery.initial, recovery.stillHeld)
    assert.equal(recovery.steady.length, 240)
    for (const point of recovery.steady) {
      assert.deepEqual(point, recovery.steady[0])
      assert.equal(point.pending, false)
      assert.equal(point.fences, 0)
      assert.equal(point.textures, 6)
      assert.equal(point.bytes, point.textures * 8 * 8 * 4)
    }
    for (const [index, receipt] of recovery.receipts.entries()) {
      assert.equal(receipt.type, 'closed')
      assert.equal(receipt.resources.textureBytes, 0)
      assert.equal(receipt.resources.pendingFence, false)
      for (const key of ['textures', 'programs', 'framebuffers', 'fences']) assert.equal(receipt.test[key], 0)
      assert.equal(receipt.test.evaluations, index === 0 ? recovery.pendingId : 2)
    }
    console.log('PASS worker recovery keeps one evaluation through real context loss at three stages, draw failure and fence timeout')
    assert.equal(recovery.peerObservation.counts.download_calls, 1)
    assert.equal(recovery.peerObservation.evaluations, 2)
    assert.equal(recovery.peerObservation.resources.epoch, 1)
    if (screenshots) await writeFile(join(screenshots, 'recovery-resources.json'), JSON.stringify(recovery, null, 2) + '\n')
    console.log('PASS recovery resources plateau across 240 frames and a second canvas delivers exact writer bytes during a stalled preview')
    const recovered = await evaluate(`(${showRecoveredPlayer})(${JSON.stringify(displayURL)},(${installRecoveryWorker}))`)
    assert.equal(recovered.frames, 1)
    assert.deepEqual(recovered.pixel, [33, 50, 67, 255])
    assert.equal(recovered.counts.color_passes, 1)
    assert.equal(recovered.status.recovery.code, 'webgl2-context-lost')
    assert.deepEqual(recovered.peer.pixel, [116, 50, 162, 255])
    assert.equal(recovered.peer.status.selected, 'webgl2')
    assert.equal(recovered.peer.status.contextEpoch, 1)
    assert.equal(recovered.peer.status.recovery, undefined)
    await screenshot('renderer-cpu-recovery')
    const restored = await evaluate('window.freejFinishRecovery()')
    assert.equal(restored.frames, 2)
    assert.deepEqual(restored.pixel, [58, 152, 114, 255])
    assert.equal(restored.counts.color_passes, 1)
    assert.equal(restored.status.recovery, undefined)
    assert.equal(restored.status.selected, 'webgl2')
    assert.equal(restored.status.contextEpoch, recovered.status.contextEpoch)
    await screenshot('renderer-context-restored')
    const closed = await evaluate('window.freejCloseRecovery()')
    for (const resources of Object.values(closed)) {
      assert.equal(resources.textureBytes, 0)
      assert.equal(resources.pendingFence, false)
      assert.equal(resources.retiredFence, false)
    }
    const resize = await evaluate(`(${verifyPlayerResize})(${JSON.stringify(displayURL)})`)
    assert.deepEqual(resize, {
      original: { frames: 1, size: [8, 8], pixel: [33, 51, 69, 255] },
      resized: { error: 'canvas-resized', frames: 1 },
      restarted: { frames: 2, size: [16, 8], pixel: [135, 169, 203, 255] }
    })
    if (screenshots) await writeFile(join(screenshots, 'renderer-recovery.json'),
      JSON.stringify({ ...recovery, player: { recovered, restored, closed }, resize }, null, 2) + '\n')
    console.log('PASS two players isolate epochs and a resized player rejects old pixels before restarting at the new extent')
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
      {renderer: ${JSON.stringify(webglRequired ? 'webgl2' : 'cpu')}, onError: error => resolve(error.message)}));
  })()`), /same origin/)
  assert.equal(await evaluate(`(async () => {
    const {playFreej} = await import('../player.mjs');
    return await new Promise((resolve, reject) => {
      const instance = playFreej(document.querySelector('#external-output'), {url:'./redirect.js'}, {
        renderer: ${JSON.stringify(webglRequired ? 'webgl2' : 'cpu')},
        onFrame() { instance.stop(); resolve(true) },
        onError: reject
      });
    });
  })()`), true)

  const guideRequests = requests.length
  await visit('guide/browser.html', '.live-demo button')
  await evaluate(`document.querySelector('.live-demo button').click()`)
  await until(() => evaluate(`document.querySelector('.live-demo [role=status]').textContent === 'Playing'`))
  assert.equal(await evaluate(`document.querySelector('.live-demo canvas').getContext('2d').getImageData(0,0,1,1).data[3]`), 255)
  // The server records the shared worker's transitive fetches.
  const guideResources = await pageResources()
  const versionedGuide = [...new Set([...requests.slice(guideRequests), ...guideResources])]
  if (screenshots) await writeFile(join(screenshots, 'deployment-requests.json'),
    JSON.stringify({ guide: versionedGuide.filter(url => url.includes('?v=')),
      transitive: [...new Set(requests.filter(url => url.includes('?v=')))] }, null, 2) + '\n')
  for (const asset of ['player.mjs', 'examples/liquid-emblem.js'])
    assert.ok(versionedGuide.includes(assetPath(asset)), 'missing fingerprinted guide request for ' + asset)
  for (const asset of ['worker.mjs', 'freej-web.wasm'])
    assert.ok(requests.includes(assetPath(asset)), 'missing fingerprinted transitive request for ' + asset)
  console.log('PASS browser versioned guide, player, worker, scene and WASI fetches under the deployment subpath')
  await screenshot('player')
  console.log('PASS browser canvas, inline script, same-origin script file, cross-origin rejection and VitePress demo')

  await visit('freej-live/examples/controls.html' + (webglRequired ? '?renderer=webgl2' : ''), '#play')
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
  await screenshot('controls-touch')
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

  await visit('freej-live/examples/svg.html?placement=bitmap&renderer=' + (webglRequired ? 'webgl2' : 'cpu'), '#play')
  const svgSnapshot = () => evaluate(`document.querySelector('#output').toDataURL()`)
  const svgState = () => evaluate(`document.querySelector('#status').value`)
  await evaluate(`document.querySelector('#play').click()`)
  await until(() => svgState().then(value => value === 'Playing'))
  await until(async () => await colorAt(286, 96) === '98,113,217,255')
  const placedBefore = await svgSnapshot()
  await until(async () => await svgSnapshot() !== placedBefore)
  await screenshot('svg-placement-moving')
  await clickAt(286, 96)
  await until(async () => await colorAt(286, 96) === '242,119,107,255')
  await screenshot('svg-placement-picked')
  await evaluate(`document.querySelector('#pause').click()`)
  assert.equal(await svgState(), 'Paused')
  const placedPaused = await svgSnapshot()
  await delay(200)
  assert.equal(await svgSnapshot(), placedPaused)
  await screenshot('svg-placement-paused')
  await evaluate(`document.querySelector('#play').click()`)
  await until(async () => await svgState() === 'Playing' && await svgSnapshot() !== placedPaused)
  await screenshot('svg-placement-resumed')
  await evaluate(`document.querySelector('#stop').click(); document.querySelector('#play').click()`)
  await until(async () => await svgState() === 'Playing' && await colorAt(286, 96) === '98,113,217,255')
  await screenshot('svg-placement-restarted')
  await evaluate(`document.querySelector('#stop').click()`)
  console.log('PASS packaged SVG placement: CSS-scaled inverse pick, visible recolor, pause, resume and restart')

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
          for (const [index, [seconds, pointerEvents]] of input.ticks.entries()) {
            const frame = await request({ type: 'frame', frameId: index + 1, seconds, pointerEvents });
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

  const colorRequests = requests.length
  const colorRenderer = webglRequired ? 'webgl2' : 'cpu'
  if (!viewport && webglRequired) {
    const example = await (await fetch(origin + assetPath('examples/audited-filters.js'))).text()
    const exampleControls = [
      { clock: 0 }, { clock: 0 }, { clock: 1 }, { clock: 1.25 }, { clock: 2, native: true }
    ]
    const source = example.replace('function scene(', 'function example(') + `
      let evaluations = 0;
      function scene(frame) {
        const event = frame.pointerEvents[0];
        if (++evaluations !== event.frameId) throw Error("audited filter replayed the scene");
        if (event.clock !== undefined && !event.native) return example(frame, event.clock);
        const base = event.hidden ? frame.source(0x00102030) : frame.vector(g => {
          g.clear(0x314261ff);
          g.color(0xfa10257f); g.fillRect(frame.width - 1, 0, 1, 1);
          g.color(0x5f0177ff); g.fillRect(0, frame.height - 2, 1, 1);
        });
        const patch = frame.solid(0x04060840);
        const input = event.clip ? frame.blend("add", patch, base, 255, [-1, 2, 6, 8]) : base;
        const filter = event.sobel ? "sobel" : "invert0r";
        const output = event.native ? frame[event.sobel ? "sobel" : "invert"](input) : frame.filter(input, filter);
        if (!event.mixed) return output;
        const temporal = frame.filter(input, "delay0r", { p1: 0.25 });
        return frame.over(output, temporal, 0);
      }
    `
    const fixtures = [...exampleControls, { sobel: true, hidden: true }, { hidden: true }, {},
      { sobel: true }, { sobel: true }, { sobel: true, clip: true, mixed: true },
      { native: true, sobel: true, hidden: true }, { native: true, hidden: true }]
    const displayFixture = fixtures[10]
    const extents = [[8, 24], [24, 8]]
    const run = renderer => evaluate(`(${exerciseWorkerSpatial})(${JSON.stringify(assetPath('player.mjs'))},
      (${installRecoveryWorker}), ${JSON.stringify(renderer)}, ${JSON.stringify(source)},
      ${JSON.stringify(fixtures)}, ${JSON.stringify({ extents, displayFixture })})`)
    const cpu = await run('cpu')
    const gpu = await run('webgl2')
    for (const [extent, { captures, display, held, drained, restored }] of gpu.entries()) {
      for (const [i, capture] of captures.entries()) {
        const fixture = fixtures[i]
        assert.equal(capture.rgba, cpu[extent].captures[i].rgba, 'real frei0r byte oracle at case ' + i)
        assert.equal(capture.counts.scene_calls, 1)
        assert.equal(capture.counts.plugin_updates, Number(Boolean(fixture.mixed)))
        assert.equal(capture.counts.spatial_passes, 1)
        assert.equal(capture.counts.download_calls, 1)
        assert.equal(capture.counts.wasm_output_copy_calls, 0)
        assert.equal(capture.actual.frameDraws, capture.counts.draw_passes)
      }
      assert.equal(captures[1].actual.frameUploads, 0)
      assert.equal(captures[9].actual.frameUploads, 0)
      assert.notEqual(captures[7].rgba, captures[8].rgba, 'Sobel must differ from inversion on border impulses')
      assert.equal(captures[11].rgba, cpu[extent].captures[5].rgba, 'explicit Sobel matches the actual plugin')
      assert.equal(captures[12].rgba, cpu[extent].captures[6].rgba, 'explicit inversion matches the actual plugin')
      assert.equal(display.counts.download_calls, 0)
      assert.equal(display.counts.spatial_passes, 1)
      if (held) {
        assert.equal(held.recovery?.code, 'webgl2-timeout')
        assert.equal(drained.recovery?.code, 'webgl2-draining')
        assert.ok(held.actual.frameDraws > 1)
        assert.equal(drained.actual.frameDraws, 0)
        assert.equal(restored.recovery, undefined)
        for (const [i, frame] of [held, drained, restored].entries()) {
          assert.equal(frame.rgba, cpu[extent].captures[10].rgba)
          assert.equal(frame.counts.scene_calls, 1)
          assert.equal(frame.counts.plugin_updates, 1)
          assert.equal(frame.actual.evaluations, display.actual.evaluations + i + 1)
        }
      }
    }
    if (screenshots) await writeFile(join(screenshots, 'audited-effects-receipts.json'),
      JSON.stringify({ fixtures, cpu, gpu }, null, 2) + '\n')
    console.log('PASS audited WebGL invert0r and Sobel: actual worker draws, real plugin bytes and once-only recovery')
  }
  if (!viewport) {
    const fixtures = gaussianFixtures()
    const gaussians = await evaluate(`(${exerciseWorkerSpatial})(${JSON.stringify(assetPath('player.mjs'))},
      (${installRecoveryWorker}), ${JSON.stringify(colorRenderer)}, ${JSON.stringify(gaussianScene)},
      ${JSON.stringify(fixtures)})`)
    const gaussianRaw = []
    assert.equal(gaussians.length, 4)
    for (const { width, height, captures, display, held, drained, restored } of gaussians) {
      assert.equal(captures.length, fixtures.length)
      const bytes = width * height * 4
      for (const [i, capture] of captures.entries()) {
        const fixture = fixtures[i]
        const input = Number(webglRequired && fixture.fixture !== 'checker')
        // Radius zero presents CPU RGBA; the first blur uploads the BGRA
        // input once, and the remaining radii sample that cached texture.
        const uploads = input * Number(fixture.radius <= 1)
        const draws = webglRequired ? 1 + Number(fixture.fixture === 'checker') + 2 * Number(fixture.radius > 0) : 0
        const readback = Number(webglRequired && (fixture.radius > 0 || !input))
        assert.equal(capture.bitmap, webglRequired)
        assert.equal(capture.recovery, undefined)
        assert.equal(capture.counts.scene_calls, 1)
        assert.equal(capture.counts.spatial_passes, webglRequired && fixture.radius ? 2 : 0)
        assert.equal(capture.counts.draw_passes, draws)
        assert.equal(capture.actual.frameDraws, draws)
        assert.equal(capture.counts.upload_calls, uploads)
        assert.equal(capture.actual.frameUploads, uploads)
        assert.equal(capture.counts.download_calls, readback)
        assert.equal(capture.counts.download_bytes, readback * bytes)
        assert.equal(capture.counts.wasm_output_copy_calls, 1 - readback)
        assert.equal(capture.counts.fallbacks, 0)
        const raw = Buffer.from(capture.rgba, 'base64')
        assert.deepEqual(raw, Buffer.from(gaussianPixels(width, height, fixture)),
          `${width}x${height} ${fixture.fixture} radius ${fixture.radius}`)
        gaussianRaw.push(raw)
        if (webglRequired && fixture.radius) {
          assert.equal(capture.resources.textureBytes, (fixture.fixture === 'checker' ? 3 : 4) * bytes)
          assert.equal(capture.resources.textureBytes, capture.actual.textures * bytes)
        }
        delete capture.rgba
      }
      assert.equal(display.bitmap, webglRequired)
      assert.equal(display.counts.spatial_passes, webglRequired ? 2 : 0)
      assert.equal(display.actual.frameDraws, webglRequired ? 3 : 0)
      assert.equal(display.counts.download_calls, 0)
      if (held) {
        for (const result of [held, drained, restored]) {
          assert.deepEqual(Buffer.from(result.rgba, 'base64'),
            Buffer.from(gaussianPixels(width, height, { fixture: 'corner', radius: 5 })))
          assert.equal(result.counts.scene_calls, 1)
        }
        assert.equal(held.recovery?.code, 'webgl2-timeout')
        assert.equal(drained.recovery?.code, 'webgl2-draining')
        for (const result of [held, drained]) {
          assert.equal(result.resources.textureBytes, 4 * bytes)
          assert.equal(result.resources.textureBytes, result.actual.textures * bytes)
          assert.equal(result.resources.retiredFence, true)
          assert.equal(result.actual.fences, 1)
        }
        assert.equal(held.actual.frameDraws, 3)
        assert.equal(drained.actual.frameDraws, 0)
        assert.equal(drained.actual.allocations, held.actual.allocations)
        assert.equal(restored.recovery, undefined)
        assert.equal(restored.resources.retiredFence, false)
        assert.equal(restored.actual.frameDraws, 3)
        assert.equal(restored.actual.evaluations, drained.actual.evaluations + 1)
      }
    }
    if (webglRequired) {
      const budget = await evaluate(`(${exerciseGaussianBudget})(${JSON.stringify(composeFixture)},
        ${JSON.stringify(truncatedGaussianFixture)}, ${JSON.stringify(gaussianWeights(5))})`)
      assert.deepEqual([budget.peak, budget.passes, budget.effects], [3, 2, 2])
      assert.equal(budget.tooSmall.admitted, false)
      assert.equal(budget.tooSmall.counts.upload_calls, 0)
      assert.equal(budget.tooSmall.counts.draw_passes, 0)
      assert.equal(budget.tooSmall.resident, 256)
      const expected = Buffer.from(gaussianPixels(8, 8, { fixture: 'corner', radius: 5 }))
      assert.equal(budget.exact.resident, 768)
      assert.equal(budget.exact.counts.upload_calls, 1)
      assert.equal(budget.exact.counts.download_calls, 1)
      assert.equal(budget.exact.counts.spatial_passes, 2)
      assert.deepEqual(Buffer.from(budget.exact.rgba, 'base64'), expected)
      assert.notDeepEqual(Buffer.from(budget.mutated.rgba, 'base64'), expected)
      if (screenshots) await writeFile(join(screenshots, 'gaussian-budget.json'), JSON.stringify(budget, null, 2) + '\n')
    }
    if (screenshots) {
      const rgba = Buffer.concat(gaussianRaw)
      await writeFile(join(screenshots, 'gaussian-parity.rgba'), rgba)
      await writeFile(join(screenshots, 'gaussian-receipts.json'), JSON.stringify({
        renderer: colorRenderer, fixtures, gaussians, rgbaSHA256: sha256(rgba)
      }, null, 2) + '\n')
    }
    console.log(`PASS ${colorRenderer} Gaussian blur: ${gaussianRaw.length} exact RGBA frames, distinct axes and bounded scratch`)

    const generators = await evaluate(`(${exerciseWorkerGenerators})(${JSON.stringify(assetPath('worker.mjs'))},
      ${JSON.stringify(colorRenderer)}, ${JSON.stringify(generatorCases)}, ${JSON.stringify(generatorScene)},
      ${JSON.stringify(pluginSource)})`)
    const gpu = Number(webglRequired)
    const rgba = []
    assert.equal(generators.display.length, generatorCases.length)
    assert.equal(generators.observed.length, generatorCases.length)
    for (const [i, fixture] of generatorCases.entries()) {
      for (const [probe, observed] of [[generators.display[i], false], [generators.observed[i], true]]) {
        assert.equal(probe.bitmap, webglRequired)
        const {counts} = probe
        assert.equal(counts.scene_calls, 1)
        assert.equal(counts.plugin_updates, 0)
        assert.equal(counts.generation_passes, gpu)
        assert.equal(counts.draw_passes, 2 * gpu)
        assert.equal(counts.composition_passes, 0)
        assert.equal(counts.upload_calls, 0)
        assert.equal(counts.upload_bytes, 0)
        assert.equal(counts.download_calls, observed ? gpu : 0)
        assert.equal(counts.download_bytes, observed ? gpu * 1024 : 0)
        assert.equal(counts.wasm_output_copy_calls, 1 - gpu)
        assert.equal(counts.fallbacks, 0)
        if (observed) {
          const bytes = Buffer.from(probe.rgba, 'base64')
          assert.deepEqual(bytes, Buffer.from(generatorPixels(fixture)), JSON.stringify(fixture))
          rgba.push(bytes)
        }
      }
    }
    assert.equal(generators.plugin.length, 3)
    for (const [i, probe] of generators.plugin.entries()) {
      const bytes = Buffer.from(probe.rgba, 'base64')
      assert.deepEqual([...bytes.subarray(0, 4)], i === 1 ? [255, 0, 0, 255] : [64, 122, 188, 0])
      assert.equal(probe.counts.scene_calls, 1)
      assert.equal(probe.counts.plugin_updates, 1)
      assert.equal(probe.counts.generation_passes, i === 1 ? 0 : gpu)
      assert.equal(probe.counts.upload_calls, i === 1 ? gpu : 0)
    }
    if (screenshots) {
      const bytes = Buffer.concat(rgba)
      await writeFile(join(screenshots, 'generator-native-parity.rgba'), bytes)
      await writeFile(join(screenshots, 'generator-receipts.json'), JSON.stringify({
        renderer: colorRenderer, fixtures: generatorCases, rgbaSha256: sha256(bytes),
        display: generators.display.map(({ counts }) => counts), observed: generators.observed.map(({ counts }) => counts),
        plugin: generators.plugin.map(({ counts }) => counts)
      }, null, 2) + '\n')
    }
    console.log(`PASS ${colorRenderer} procedural sources: 64 exact RGBA vectors, zero direct uploads and three real frei0r updates`)
  }
  await visit('freej-live/examples/color.html?renderer=' + colorRenderer, '#play')
  if (webglRequired) {
    const fixtures = [1, 3, 8, 9, 'key', 'no-key', 'fork', 'repeat', 'plugin'].map(name => ({ name }))
    const scene = `
      let frameCount = 0;
      function scene(frame) {
        const { name, frameId } = frame.pointerEvents[0];
        if (++frameCount !== frameId) throw Error('color chain was evaluated out of order');
        const source = frame.vector(g => {
          g.clear(0);
          g.color(0xb39d36a0); g.fillRect(0, 0, 4, 8);
          g.color(0x35adc000); g.fillRect(4, 0, 4, 4);
          g.color(0x46639a69); g.fillRect(4, 4, 4, 4);
        });
        function grade(input, count) {
          const names = ['brightness', 'contrast', 'saturation'], amounts = [.035, 1.08, .72];
          for (let i = 0; i < count; ++i)
            input = frame.color('native:' + names[i % 3], input, { amount: amounts[i % 3] });
          return input;
        }
        if (typeof name === 'number') return grade(source, name);
        const first = grade(source, 2);
        if (name === 'key') return grade(frame.color('native:chroma-key', first, {
          key: [.76, .66, .23], threshold: .06
        }), 3);
        if (name === 'no-key') return grade(first, 3);
        if (name === 'plugin') return grade(frame.filter(first, 'brightness', { p1: 0.75 }), 3);
        if (name === 'fork') return frame.over(grade(first, 2), grade(first, 3));
        return frame.over(first, first);
      }`
    async function runColorChains(renderer) {
      const options = { extents: [[8, 8]], displayFixture: { name: 9 }, holdFence: false }
      const args = [renderer, scene, fixtures, options].map(value => JSON.stringify(value)).join(',')
      const [result] = await evaluate(`(${exerciseWorkerSpatial})(${JSON.stringify(assetPath('player.mjs'))},(${installRecoveryWorker}),${args})`)
      return result
    }
    const cpu = await runColorChains('cpu')
    const gpu = await runColorChains('webgl2')
    const fused = fixtures.map(({ name }, i) => ({ name, cpu: cpu.captures[i], gpu: gpu.captures[i] }))
    if (screenshots) await writeFile(join(screenshots, 'color-chain-graphs.json'), JSON.stringify({ fused,
      display: gpu.display }, null, 2) + '\n')
    const colorDraws = [1, 1, 1, 2, 3, 1, 3, 1, 1]
    fused.forEach(({ name, cpu, gpu }, i) => {
      assert.equal(gpu.rgba, cpu.rgba, 'fused production graph pixels: ' + name)
      assert.equal(gpu.counts.color_passes, colorDraws[i], 'fused production graph color draws: ' + name)
      assert.equal(gpu.counts.draw_passes, 1 + colorDraws[i] + Number(name === 'fork' || name === 'repeat'))
      assert.equal(gpu.actual.frameDraws, gpu.counts.draw_passes, 'actual worker draw calls: ' + name)
      assert.equal(gpu.counts.scene_calls, 1)
      assert.equal(gpu.counts.plugin_updates, Number(name === 'plugin'))
      assert.equal(gpu.counts.wasm_output_copy_calls, 0)
      assert.equal(gpu.counts.download_calls, 1)
      assert.equal(gpu.counts.fallbacks, 0)
    })
    assert.notEqual(fused[2].gpu.rgba, fused[3].gpu.rgba, 'the ninth operation must change worker graph pixels')
    const keyed = Buffer.from(fused.find(({ name }) => name === 'key').gpu.rgba, 'base64')
    const unkeyed = Buffer.from(fused.find(({ name }) => name === 'no-key').gpu.rgba, 'base64')
    assert.equal(keyed.length, unkeyed.length)
    assert.ok(keyed.some((byte, i) => i % 4 === 3 && byte < unkeyed[i]), 'key must reduce alpha')
    assert.ok(keyed.some((byte, i) => i % 4 === 3 && byte > 0 && byte === unkeyed[i]), 'key must retain some covered pixels')
    assert.ok(keyed.every((byte, i) => i % 4 === 3 ? byte <= unkeyed[i] : byte === unkeyed[i]),
      'key must only reduce alpha, including hidden RGB')
    assert.equal(gpu.display.actual.frameDraws, 3)
    assert.equal(gpu.display.counts.download_calls, 0)
    console.log('PASS production WebGL graphs: exact 1/3/8/9 color chains, key, fork, repeated edges and once-only plugin')
  }
  const colorFrames = await evaluate(`(async () => {
    const { renderFreejFrames } = await import(${JSON.stringify(assetPath('player.mjs'))});
    const canvas = (width, height) => Object.assign(document.createElement('canvas'), { width, height });
    const options = { renderer: ${JSON.stringify(colorRenderer)}, fps: 1, frameStatsLimit: ${colorCases.length} };
    const fixtures = [];
    const swatches = await renderFreejFrames({ text: ${JSON.stringify(colorSource)} }, {
      ...options, canvas: canvas(8, 8), frames: ${colorCases.length},
      write(bytes, index, seconds) { fixtures.push({ index, seconds, bytes: Array.from(bytes) }); }
    });
    let example;
    const scene = { url: ${JSON.stringify(assetPath('examples/color.js'))} };
    const demo = await renderFreejFrames(scene, {
      ...options, canvas: canvas(320, 192), frames: 1,
      write(bytes) { example = Array.from(bytes); }
    });
    const preview = canvas(320, 192);
    const playback = await renderFreejFrames(scene, { ...options, canvas: preview, frames: 1 });
    const displayed = preview.getContext('2d').getImageData(0, 0, 320, 192);
    const shortScene = { text: 'function scene(frame) {' +
      'const green = frame.vector(g => g.clear(0x00ff00ff));' +
      'return frame.color("native:chroma-key", green);' +
      '}' };
    let shortBytes;
    const short = await renderFreejFrames(shortScene, {
      ...options, canvas: canvas(8, 8), frames: 1,
      write(bytes) { shortBytes = Array.from(bytes); }
    });
    return { fixtures, example, displayed: Array.from(displayed.data), swatches: swatches.frameStats,
      demo: demo.frameStats, playback: playback.frameStats, short: short.frameStats, shortBytes };
  })()`)
  assert.equal(colorFrames.fixtures.length, colorCases.length)
  colorFrames.fixtures.forEach(({ index, seconds, bytes }, i) => {
    assert.equal(index, i)
    assert.equal(seconds, colorCases[i].status)
    assert.deepEqual(Uint8Array.from(bytes), colorCases[i].expected, colorCases[i].name)
  })
  verifyColorExample(colorFrames.example)
  assert.deepEqual(colorFrames.displayed, colorFrames.example, 'display-only and observed opaque demo pixels')
  assert.deepEqual(colorFrames.shortBytes, Array.from({ length: 64 }, () => [0, 255, 0, 0]).flat())
  if (webglRequired) {
    for (const [i, { counts }] of colorFrames.swatches.frames.entries()) {
      const uploads = i === 0 ? 2 : 0
      assert.equal(counts.color_passes, 1, 'swatch color must execute on the device')
      assert.equal(counts.composition_passes, 1)
      assert.equal(counts.draw_passes, 3)
      assert.equal(counts.upload_calls, uploads)
      assert.equal(counts.upload_bytes, uploads * 8 * 8 * 4)
      assert.equal(counts.download_calls, 1)
      assert.equal(counts.download_bytes, 8 * 8 * 4)
      assert.equal(counts.wasm_output_copy_calls, 0)
      assert.equal(counts.fallbacks, 0)
    }
    const { counts } = colorFrames.demo.latest
    assert.equal(counts.scene_calls, 1)
    assert.equal(counts.color_passes, 2)
    assert.equal(counts.composition_passes, 1)
    assert.equal(counts.draw_passes, 4)
    assert.equal(counts.upload_calls, 2)
    assert.equal(counts.upload_bytes, 2 * 320 * 192 * 4)
    assert.equal(counts.download_calls, 1)
    assert.equal(counts.download_bytes, 320 * 192 * 4)
    assert.equal(counts.wasm_output_copy_calls, 0)
    assert.equal(counts.fallbacks, 0)
    const display = colorFrames.playback.latest.counts
    assert.equal(display.scene_calls, 1)
    assert.equal(display.color_passes, 2)
    assert.equal(display.composition_passes, 1)
    assert.equal(display.draw_passes, 4)
    assert.equal(display.upload_calls, 2)
    assert.equal(display.upload_bytes, 2 * 320 * 192 * 4)
    assert.equal(display.download_calls, 0)
    assert.equal(display.wasm_output_copy_calls, 0)
    assert.equal(display.writer_calls, 0)
    assert.equal(display.fallbacks, 0)
    const short = colorFrames.short.latest.counts
    assert.equal(short.color_passes, 1)
    assert.equal(short.composition_passes, 0)
    assert.equal(short.draw_passes, 2)
    assert.equal(short.upload_calls, 1)
    assert.equal(short.download_calls, 1)
    assert.equal(short.wasm_output_copy_calls, 0)
    assert.equal(short.fallbacks, 0)
  }

  const colorStatus = () => evaluate("document.querySelector('#status').value")
  const colorClick = id => evaluate(`document.getElementById(${JSON.stringify(id)}).click()`)
  const colorSample = () => evaluate(`Array.from(document.querySelector('#output').getContext('2d')
    .getImageData(4, 4, 1, 1).data)`)
  await colorClick('play')
  await until(async () => await colorStatus() === 'Playing')
  assert.deepEqual(await colorSample(), [25, 41, 64, 255])
  assert.ok(await evaluate(`document.querySelector('#output').getBoundingClientRect().width >
    document.querySelector('#output').width`))
  await screenshot('color-keyed')
  await colorClick('key')
  await until(async () => (await colorSample())[1] === 255)
  assert.deepEqual(await colorSample(), [0, 255, 0, 255])
  await colorClick('pause')
  assert.equal(await colorStatus(), 'Paused')
  const frozen = await evaluate("document.querySelector('#output').toDataURL()")
  await delay(120)
  assert.equal(await evaluate("document.querySelector('#output').toDataURL()"), frozen)
  await screenshot('color-unkeyed-paused')
  await colorClick('play')
  await until(async () => await colorStatus() === 'Playing')
  await colorClick('stop')
  assert.equal(await colorStatus(), 'Stopped')
  await colorClick('play')
  await until(async () => await colorStatus() === 'Playing')
  assert.deepEqual(await colorSample(), [25, 41, 64, 255])
  await screenshot('color-restarted')
  await colorClick('stop')
  const versionedColor = [...new Set([...requests.slice(colorRequests), ...await pageResources()])]
  for (const asset of ['examples/color.js', 'player.mjs'])
    assert.ok(versionedColor.includes(assetPath(asset)), 'missing fingerprinted color request for ' + asset)
  for (const asset of ['worker.mjs', 'freej-web.wasm'])
    assert.ok(requests.includes(assetPath(asset)), 'missing fingerprinted color transitive request for ' + asset)
  if (screenshots) await writeFile(join(screenshots, 'color.json'), JSON.stringify({
    renderer: colorRenderer, versionedColor, exampleSha256: sha256(Uint8Array.from(colorFrames.example)),
    swatches: colorFrames.swatches, demo: colorFrames.demo, playback: colorFrames.playback,
    short: colorFrames.short,
    fixtureSha256: colorFrames.fixtures.map(({ bytes }) => sha256(Uint8Array.from(bytes)))
  }, null, 2) + '\n')
  console.log('PASS browser native color: 14 exact RGBA fixtures and packaged playback, key, pause, resume and restart')

  const transitionRequests = requests.length
  await visit('freej-live/examples/transition.html?renderer=' + colorRenderer, '#play')
  const transition = await evaluate(`(${exerciseTransitionSequence})(${JSON.stringify(assetPath('player.mjs'))},
    ${JSON.stringify(assetPath('examples/transition.js'))}, ${JSON.stringify(colorRenderer)})`)
  for (const {mode, outputs, displayed, result} of transition.demo) {
    assert.equal(result.renderer.selected, colorRenderer, mode)
    assert.equal(result.completed, 6)
    assert.equal(result.written, 6)
    assert.equal(result.displayed, 6)
    assert.deepEqual(outputs.map(({index, seconds}) => [index, seconds]),
      Array.from({length: 6}, (_, i) => [i, i / 4]))
    assert.ok(new Set(outputs.map(({sha256}) => sha256)).size >= 4, 'indexed transition must advance')
    assert.equal(displayed, outputs.at(-1).sha256, 'opaque canvas must show the final input observation')
  }
  assert.deepEqual(transition.demo[0].outputs, transition.demo[1].outputs)
  for (const [i, pixel] of [[36, 108, 165, 255], [120, 83, 92, 255], [204, 57, 18, 255]].entries())
    assert.deepEqual(Buffer.from(transition.exact[i], 'base64'), Buffer.from(Array.from({length: 128}, () => pixel).flat()))
  for (const [i, pixel] of [[36, 108, 165, 255], [204, 57, 18, 255], [204, 57, 18, 255]].entries())
    assert.deepEqual(Buffer.from(transition.masked[i], 'base64'), Buffer.from(Array.from({length: 128}, () => pixel).flat()))
  assert.equal(transition.written, 1)
  assert.match(transition.error.message, /wrong number of input layers/)
  assert.equal(transition.error.progress.completed, 1)
  assert.equal(transition.error.progress.displayed, 1)
  assert.equal(transition.error.progress.frameStats.latest.counts.transition_passes, 0)
  if (webglRequired) {
    for (const [stats, downloads, composed] of [
      ...transition.demo.map(({result}) => [result.frameStats, 1, true]),
      [transition.preview.frameStats, 0, true], [transition.short.frameStats, 1, false]
    ]) {
      for (const [i, {counts}] of stats.frames.entries()) {
        const uploads = i === 0 ? 2 : 0
        assert.equal(counts.scene_calls, 1)
        assert.equal(counts.transition_passes, 1)
        assert.equal(counts.upload_calls, uploads, 'retain unchanged transition inputs')
        assert.equal(counts.upload_bytes, uploads * (composed ? 320 * 192 * 4 : 16 * 8 * 4))
        assert.equal(counts.color_passes, Number(composed))
        assert.equal(counts.composition_passes, Number(composed))
        assert.equal(counts.draw_passes, composed ? 4 : 2)
        assert.equal(counts.download_calls, downloads)
        assert.equal(counts.wasm_output_copy_calls, 0)
        assert.equal(counts.fallbacks, 0)
      }
    }
    for (const [i, {counts}] of transition.matte.frameStats.frames.entries()) {
      assert.equal(counts.transition_passes, 1)
      assert.equal(counts.upload_calls, i === 0 ? 3 : 0)
      assert.equal(counts.draw_passes, 2)
      assert.equal(counts.download_calls, 1)
      assert.equal(counts.wasm_output_copy_calls, 0)
      assert.equal(counts.fallbacks, 0)
    }
  }
  console.log('PASS packaged transition: exact indexed live/render observations and prepublication matte rejection')

  const position = await evaluate(`(() => {
    const rect = document.querySelector('#output').getBoundingClientRect();
    return {x: rect.left + rect.width / 2, y: rect.top + rect.height / 2, width: rect.width,
      scroll: document.documentElement.scrollWidth, viewport: document.documentElement.clientWidth};
  })()`)
  assert.notEqual(position.width, 320, 'the pointer targets a CSS-scaled canvas')
  assert.equal(position.scroll, position.viewport, 'controls must fit the viewport')
  const {x, y} = position
  const canvasClick = async () => {
    await call('Input.dispatchMouseEvent', {type: 'mousePressed', x, y, button: 'left', clickCount: 1})
    await call('Input.dispatchMouseEvent', {type: 'mouseReleased', x, y, button: 'left', clickCount: 1})
  }
  const modeLabel = () => evaluate("document.querySelector('#mode').value")
  const queuedClicks = () => evaluate("window.transitionPlaybackProbe.clicks")
  await evaluate(`(${installTransitionPlaybackProbe})()`)
  await colorClick('play')
  await until(() => evaluate('window.transitionPlaybackProbe.loading'))
  assert.equal(await colorStatus(), 'Loading')
  await canvasClick()
  assert.equal(await modeLabel(), 'Wipe from right', 'the label follows an accepted startup click')
  assert.equal((await queuedClicks()).length, 0)
  await evaluate('window.transitionPlaybackProbe.release()')
  await until(async () => await colorStatus() === 'Playing')
  const [startupClick] = await queuedClicks()
  assert.equal((await queuedClicks()).length, 1, 'a startup click must be sent to the scene exactly once')
  assert.ok(Math.abs(startupClick.x - 160) < 1 && Math.abs(startupClick.y - 96) < 1)
  await screenshot('transition-playing')
  await canvasClick()
  await until(async () => await modeLabel() === 'Wipe from top')
  for (let i = 0; i < 2; ++i) await colorClick('next')
  assert.equal(await evaluate("document.querySelector('#mode').value"), 'Luma matte')
  await delay(350)
  await colorClick('pause')
  assert.equal(await colorStatus(), 'Paused')
  const pausedClicks = (await queuedClicks()).length
  await canvasClick()
  assert.equal(await modeLabel(), 'Luma matte')
  assert.equal((await queuedClicks()).length, pausedClicks)
  const frozenTransition = await evaluate("document.querySelector('#output').toDataURL()")
  await delay(120)
  assert.equal(await evaluate("document.querySelector('#output').toDataURL()"), frozenTransition)
  await screenshot('transition-matte-paused')
  await colorClick('play')
  await until(async () => await colorStatus() === 'Playing')
  await until(async () => await evaluate("document.querySelector('#output').toDataURL()") !== frozenTransition)
  assert.equal((await queuedClicks()).length, 4)
  await evaluate('window.transitionPlaybackProbe.fail()')
  await until(async () => await colorStatus() === 'Transition worker failed')
  assert.equal(await modeLabel(), 'Wipe from left', 'a terminated session resets the selection')
  if (viewport) assert.ok(await evaluate("document.querySelector('#status').getBoundingClientRect().bottom <= innerHeight"))
  else await evaluate("document.querySelector('#status').scrollIntoView({block: 'end'})")
  await screenshot('transition-error')
  await colorClick('play')
  await until(async () => await colorStatus() === 'Playing')
  assert.equal(await modeLabel(), 'Wipe from left')
  await colorClick('stop')
  assert.equal(await colorStatus(), 'Stopped')
  await colorClick('play')
  await until(async () => await colorStatus() === 'Playing')
  assert.equal(await evaluate("document.querySelector('#mode').value"), 'Wipe from left')
  await screenshot('transition-restarted')
  await colorClick('stop')
  await evaluate('window.transitionPlaybackProbe.restore()')
  await evaluate(`window.TransitionTestWorker = Worker;
    window.Worker = class { constructor() { throw Error('Transition worker unavailable'); } };`)
  try {
    await colorClick('play')
    const expected = webglRequired ? 'FreeJ worker could not start.' : 'Transition worker unavailable'
    await until(async () => await colorStatus() === expected)
    if (viewport) assert.ok(await evaluate("document.querySelector('#status').getBoundingClientRect().bottom <= innerHeight"))
    else await evaluate("document.querySelector('#status').scrollIntoView({block: 'end'})")
    await screenshot('transition-start-error')
  } finally { await evaluate('window.Worker = window.TransitionTestWorker') }
  const versionedTransition = [...new Set([...requests.slice(transitionRequests), ...await pageResources()])]
  for (const file of ['examples/transition.js', 'player.mjs'])
    assert.ok(versionedTransition.includes(assetPath(file)), 'missing fingerprinted transition request for ' + file)
  if (screenshots) await writeFile(join(screenshots, 'transition.json'), JSON.stringify({
    renderer: colorRenderer, position, startupClick, versionedTransition, ...transition
  }, null, 2) + '\n')
  console.log('PASS transition demo controls: pointer, mode, CSS scale, pause/resume, restart and visible error')

  const proceduralStart = requests.length
  await visit('freej-live/examples/procedural.html?renderer=' + colorRenderer, '#play')
  if (!viewport) {
    const chain = await evaluate(`(${exerciseProceduralChain})(${JSON.stringify(assetPath('player.mjs'))},
      ${JSON.stringify(assetPath('examples/procedural.js'))}, ${JSON.stringify(colorRenderer)},
      ${JSON.stringify(proceduralTicks)}, (${installRecoveryWorker}))`)
    const gpu = Number(webglRequired)
    const raw = []
    let raster = false
    assert.equal(chain.display.length, proceduralTicks.length)
    assert.equal(chain.observed.length, proceduralTicks.length)
    for (const [i, [seconds, toggle]] of proceduralTicks.entries()) {
      if (toggle) raster = !raster
      for (const [probe, observed] of [[chain.display[i], false], [chain.observed[i], true]]) {
        assert.equal(probe.bitmap, webglRequired)
        assert.equal(probe.recovery, undefined)
        const {counts, actual} = probe
        assert.equal(counts.scene_calls, 1)
        assert.equal(counts.plugin_updates, 0)
        assert.equal(counts.generation_passes, gpu * 2)
        assert.equal(counts.transition_passes, gpu)
        assert.equal(counts.color_passes, gpu)
        assert.equal(counts.composition_passes, gpu * (1 + Number(raster)))
        assert.equal(counts.draw_passes, gpu * (6 + Number(raster)))
        assert.equal(actual.frameDraws, counts.draw_passes)
        assert.equal(counts.upload_calls, raster ? gpu : 0)
        assert.equal(actual.frameUploads, counts.upload_calls)
        assert.equal(counts.upload_bytes, counts.upload_calls * 2048)
        assert.equal(counts.download_calls, observed ? gpu : 0)
        assert.equal(counts.download_bytes, counts.download_calls * 2048)
        assert.equal(actual.readbacks, observed ? gpu * (i + 1) : 0)
        assert.equal(counts.wasm_output_copy_calls, 1 - gpu)
        assert.equal(actual.materializations, 0)
        if (webglRequired) assert.equal(actual.evaluations, i + 1)
        if (observed) {
          const bytes = Buffer.from(probe.rgba, 'base64')
          assert.deepEqual(bytes, Buffer.from(proceduralPixels(seconds, raster)),
            `procedural chain mismatch at ${seconds}, raster ${raster}`)
          raw.push(bytes)
        }
      }
    }
    if (webglRequired) {
      const {link, afterLink, lost, afterLoss, cpuOnly, afterCpuOnly} = chain.faults
      const inverse = Buffer.from(proceduralPixels(0, false).map((value, i) => i % 4 === 3 ? value : 255 - value))
      const outcomes = [
        [link, 'webgl2-shader', false, 0, 0, 0, proceduralPixels(.25, false)],
        [afterLink, undefined, true, 6, 0, 2, proceduralPixels(.25, false)],
        [lost, 'webgl2-context-lost', false, 1, 0, 1, proceduralPixels(1.75, true)],
        [afterLoss, undefined, true, 7, 1, 2, proceduralPixels(1.875, true)],
        [cpuOnly, undefined, true, 1, 1, 0, inverse],
        [afterCpuOnly, undefined, true, 6, 0, 2, proceduralPixels(0, false)]
      ]
      for (const [i, [probe, code, bitmap, draws, uploads, generations, rgba]] of outcomes.entries()) {
        assert.equal(probe.recovery?.code, code)
        assert.equal(probe.bitmap, bitmap)
        assert.equal(probe.counts.scene_calls, 1)
        assert.equal(probe.actual.evaluations, i + 1)
        assert.equal(probe.counts.plugin_updates, Number(probe === cpuOnly))
        assert.equal(probe.counts.draw_passes, draws)
        assert.equal(probe.actual.frameDraws, draws)
        assert.equal(probe.counts.generation_passes, generations)
        assert.equal(probe.counts.upload_calls, uploads)
        assert.equal(probe.actual.frameUploads, uploads)
        assert.equal(probe.counts.fallbacks, Number(Boolean(code)))
        assert.deepEqual(Buffer.from(probe.rgba, 'base64'), Buffer.from(rgba))
      }
      assert.equal(link.actual.failedLinks, 1)
      assert.equal(afterLink.actual.failedLinks, 1)
      assert.ok(lost.epoch > afterLink.epoch)
      assert.equal(afterLoss.epoch, lost.epoch)
      assert.equal(cpuOnly.counts.wasm_output_copy_calls, 1)
      assert.equal(cpuOnly.counts.download_calls, 0)
      console.log('PASS procedural chain link failure, real context restoration and once-only CPU frei0r stage')
    }
    if (screenshots) {
      const bytes = Buffer.concat(raw)
      await writeFile(join(screenshots, 'procedural-chain.rgba'), bytes)
      await writeFile(join(screenshots, 'procedural-chain.json'), JSON.stringify({
        renderer: colorRenderer, proceduralTicks, rgbaSha256: sha256(bytes),
        display: chain.display, observed: chain.observed, faults: chain.faults
      }, null, 2) + '\n')
    }
    console.log(`PASS ${colorRenderer} procedural chain: 9 exact frames and separate display-only draw and transfer receipts`)
  }
  const proceduralLayout = await evaluate(`(() => {
    const box = document.querySelector('#output').getBoundingClientRect();
    return {x: box.left + box.width / 2, y: box.top + box.height / 2, width: box.width,
      scroll: document.documentElement.scrollWidth, clientWidth: document.documentElement.clientWidth,
      viewport: innerWidth, height: innerHeight,
      dpr: devicePixelRatio, font: getComputedStyle(document.documentElement).fontSize};
  })()`)
  assert.notEqual(proceduralLayout.width, 320)
  assert.equal(proceduralLayout.scroll, proceduralLayout.clientWidth)
  const rasterPressed = () => evaluate("document.querySelector('#raster').getAttribute('aria-pressed')")
  const paint = () => evaluate("document.querySelector('#output').toDataURL()")
  const marked = () => evaluate(`(() => {
    const data = document.querySelector('#output').getContext('2d').getImageData(0, 77, 320, 1).data;
    for (let i = 0; i < data.length; i += 4)
      if (data[i] === 94 && data[i + 1] === 242 && data[i + 2] === 212 && data[i + 3] === 255) return true;
    return false;
  })()`)
  await colorClick('play')
  await until(async () => await colorStatus() === 'Playing')
  await screenshot('procedural-playing')
  const proceduralPointer = { x: proceduralLayout.x, y: proceduralLayout.y, button: 'left', clickCount: 1 }
  await call('Input.dispatchMouseEvent', {type: 'mousePressed', ...proceduralPointer})
  await call('Input.dispatchMouseEvent', {type: 'mouseReleased', ...proceduralPointer})
  assert.equal(await rasterPressed(), 'true')
  await until(marked)
  await colorClick('pause')
  assert.equal(await colorStatus(), 'Paused')
  const proceduralPaused = await paint()
  await delay(120)
  assert.equal(await paint(), proceduralPaused)
  await screenshot('procedural-mixed-paused')
  await colorClick('play')
  await until(async () => await colorStatus() === 'Playing' && await paint() !== proceduralPaused)
  await colorClick('raster')
  assert.equal(await rasterPressed(), 'false')
  await until(async () => !await marked())
  await colorClick('stop')
  assert.equal(await colorStatus(), 'Stopped')
  await colorClick('play')
  await until(async () => await colorStatus() === 'Playing')
  assert.equal(await rasterPressed(), 'false')
  await screenshot('procedural-restarted')
  await colorClick('stop')
  await evaluate(`window.ProceduralTestWorker = Worker;
    window.Worker = class { constructor() { throw Error('Procedural worker unavailable'); } };`)
  try {
    await colorClick('play')
    const expected = webglRequired ? 'FreeJ worker could not start.' : 'Procedural worker unavailable'
    await until(async () => await colorStatus() === expected)
    if (viewport) assert.ok(await evaluate("document.querySelector('#status').getBoundingClientRect().bottom <= innerHeight"))
    await screenshot('procedural-error')
  } finally { await evaluate('window.Worker = window.ProceduralTestWorker') }
  const proceduralRequests = [...new Set([...requests.slice(proceduralStart), ...await pageResources()])]
  for (const file of ['examples/procedural.js', 'player.mjs'])
    assert.ok(proceduralRequests.includes(assetPath(file)), 'missing fingerprinted procedural request for ' + file)
  for (const file of ['worker.mjs', 'freej-web.wasm'])
    assert.ok(requests.includes(assetPath(file)), 'missing fingerprinted procedural transitive request for ' + file)
  if (screenshots) await writeFile(join(screenshots, 'procedural-layout.json'), JSON.stringify({
    renderer: colorRenderer, layout: proceduralLayout, proceduralRequests
  }, null, 2) + '\n')
  console.log('PASS procedural demo controls: CSS-scaled pointer, foreground toggle, pause/resume, restart and visible error')
  if (!viewport) {
    const displayFixture = { fixture: 'noise', kernel: kernels[3] }
    const spatialOptions = { extents: [[8, 24], [24, 8]], displayFixture, holdFence: false }
    const convolutions = await evaluate(`(${exerciseWorkerSpatial})(${JSON.stringify(assetPath('player.mjs'))},
      (${installRecoveryWorker}), ${JSON.stringify(colorRenderer)}, ${JSON.stringify(convolutionScene)},
      ${JSON.stringify(convolutionFixtures)}, ${JSON.stringify(spatialOptions)})`)
    const convolutionRaw = []
    assert.equal(convolutions.length, spatialOptions.extents.length)
    for (const { width, height, captures, display } of convolutions) {
      const gpu = Number(webglRequired), bytes = width * height * 4
      assert.equal(captures.length, convolutionFixtures.length)
      for (const [i, capture] of captures.entries()) {
        const fixture = convolutionFixtures[i], noise = Number(fixture.fixture === 'noise')
        const uploads = gpu * noise * Number(i === 0 || convolutionFixtures[i - 1].fixture !== fixture.fixture)
        const raw = Buffer.from(capture.rgba, 'base64')
        assert.deepEqual(raw, Buffer.from(convolutionPixels(width, height, fixture)),
          `${width}x${height} ${fixture.fixture} ${fixture.kernel.name}`)
        assert.equal(capture.bitmap, webglRequired)
        assert.equal(capture.recovery, undefined)
        assert.equal(capture.counts.scene_calls, 1)
        assert.equal(capture.counts.spatial_passes, gpu)
        assert.equal(capture.counts.generation_passes, gpu * (1 - noise))
        assert.equal(capture.actual.frameDraws, gpu * (3 - noise))
        assert.equal(capture.counts.upload_calls, uploads)
        assert.equal(capture.actual.frameUploads, uploads)
        assert.equal(capture.counts.download_calls, gpu)
        assert.equal(capture.counts.download_bytes, gpu * bytes)
        assert.equal(capture.counts.wasm_output_copy_calls, 1 - gpu)
        assert.equal(capture.counts.fallbacks, 0)
        if (gpu) {
          assert.equal(capture.resources.textureBytes, (noise ? 2 : 3) * bytes)
          assert.equal(capture.resources.textureBytes, capture.actual.textures * bytes)
        }
        convolutionRaw.push(raw)
        delete capture.rgba
      }
      assert.equal(display.bitmap, webglRequired)
      assert.equal(display.counts.spatial_passes, gpu)
      assert.equal(display.counts.download_calls, 0)
      assert.equal(display.actual.frameDraws, 2 * gpu)
    }
    if (webglRequired) {
      const input = convolutionPixels(8, 24, { fixture: 'noise', kernel: kernels[0] })
      const {normal, reversed} = await evaluate(`(${exerciseConvolutionControl})(${JSON.stringify(composeFixture)},
        ${JSON.stringify(reversedConvolutionFixture)}, 8, 24, ${JSON.stringify(Array.from(input))},
        ${JSON.stringify(displayFixture.kernel)})`)
      const expected = Buffer.from(convolutionPixels(8, 24, displayFixture))
      const flipped = Buffer.from(convolutionPixels(8, 24, displayFixture, 'reversed'))
      assert.notDeepEqual(flipped, expected)
      for (const [output, oracle] of [[normal, expected], [reversed, flipped]]) {
        assert.equal(output.counts.spatial_passes, 1)
        assert.equal(output.counts.draw_passes, 1)
        assert.equal(output.counts.download_calls, 1)
        assert.deepEqual(Buffer.from(output.rgba, 'base64'), oracle)
      }
      if (screenshots) await writeFile(join(screenshots, 'convolution-controls.json'),
        JSON.stringify({ normal, reversed }, null, 2) + '\n')
    }
    if (screenshots) {
      const rgba = Buffer.concat(convolutionRaw)
      await writeFile(join(screenshots, 'convolution-parity.rgba'), rgba)
      await writeFile(join(screenshots, 'convolution-receipts.json'), JSON.stringify({
        renderer: colorRenderer, convolutionFixtures, convolutions, rgbaSHA256: sha256(rgba)
      }, null, 2) + '\n')
    }
    const route = webglRequired ? 'one resident pass' : 'scalar output'
    console.log(`PASS ${colorRenderer} convolution: ${convolutionRaw.length} exact RGBA frames, signed bounds and ${route}`)

    const options = { extents: [[16, 16], [24, 8]], displayFixture: glowFixtures[4] }
    const glows = await evaluate(`(${exerciseWorkerSpatial})(${JSON.stringify(assetPath('player.mjs'))},
      (${installRecoveryWorker}), ${JSON.stringify(colorRenderer)}, ${JSON.stringify(glowFixtureScene)},
      ${JSON.stringify(glowFixtures)}, ${JSON.stringify(options)})`)
    const raw = []
    // Impulse, border and overlap keep their inputs while only controls
    // change. The CPU presentation of zero gain uses the fallback upload.
    const glowUploads = [1, 0, 1, 0, 2, 0, 1, 0]
    const glowTextures = [3, 3, 3, 3, 5, 5, 5, 6]
    for (const {width, height, captures, display, held, drained, restored} of glows) {
      assert.equal(captures.length, glowFixtures.length)
      const gpu = Number(webglRequired), bytes = width * height * 4
      for (const [i, capture] of captures.entries()) {
        const {fixture, controls} = glowFixtures[i]
        const active = controls.gain !== 0
        const passes = active ? (controls.radius === 0 ? 2 : 4) : 0
        const generate = Number(fixture === 'hidden')
        const composite = Number(fixture === 'overlap' && active)
        const source = glowFixturePixels(width, height, fixture)
        const expected = Buffer.from(glowPixels(source, width, height, controls))
        const pixels = Buffer.from(capture.rgba, 'base64')
        assert.deepEqual(pixels, expected, `${width}x${height} glow case ${i}`)
        assert.equal(capture.bitmap, webglRequired)
        assert.equal(capture.recovery, undefined)
        assert.equal(capture.counts.scene_calls, 1)
        assert.equal(capture.counts.spatial_passes, gpu * passes)
        assert.equal(capture.counts.generation_passes, gpu * generate)
        assert.equal(capture.counts.composition_passes, gpu * composite)
        assert.equal(capture.actual.frameDraws, gpu * (passes + generate + composite + 1))
        assert.equal(capture.actual.frameUploads, gpu * glowUploads[i])
        assert.equal(capture.counts.download_calls, gpu * Number(active))
        assert.equal(capture.counts.wasm_output_copy_calls, 1 - gpu * Number(active))
        assert.equal(capture.counts.fallbacks, 0)
        if (gpu) {
          assert.equal(capture.resources.textureBytes, glowTextures[i] * bytes)
          assert.equal(capture.resources.textureBytes, capture.actual.textures * bytes)
          assert.equal(capture.actual.allocations, 1 + glowTextures[i])
        }
        raw.push(pixels)
        delete capture.rgba
      }
      assert.equal(display.bitmap, webglRequired)
      assert.equal(display.counts.spatial_passes, 4 * gpu)
      assert.equal(display.actual.frameDraws, 6 * gpu)
      assert.equal(display.counts.download_calls, 0)
      if (gpu && width === 16) {
        const { fixture, controls } = options.displayFixture
        const expected = Buffer.from(glowPixels(glowFixturePixels(width, height, fixture), width, height, controls))
        for (const result of [held, drained, restored]) {
          assert.deepEqual(Buffer.from(result.rgba, 'base64'), expected)
          assert.equal(result.counts.scene_calls, 1)
        }
        assert.equal(held.recovery?.code, 'webgl2-timeout')
        assert.equal(drained.recovery?.code, 'webgl2-draining')
        assert.equal(drained.actual.frameDraws, 0)
        assert.equal(drained.actual.allocations, held.actual.allocations)
        assert.equal(held.resources.retiredFence, true)
        assert.equal(held.resources.textureBytes, 6 * bytes)
        assert.equal(held.resources.textureBytes, held.actual.textures * bytes)
        assert.equal(restored.recovery, undefined)
        assert.equal(restored.counts.spatial_passes, 4)
      }
    }
    if (webglRequired) {
      const input = glowFixturePixels(16, 16, 'hidden')
      const glow = {...glowDefaults, weights: gaussianWeights(glowDefaults.radius)}
      const controls = await evaluate(`(${exerciseGlowControls})(${JSON.stringify(composeFixture)},
        ${JSON.stringify(hiddenGlowFixture)}, 16, 16, ${JSON.stringify(Array.from(input))}, ${JSON.stringify(glow)})`)
      assert.deepEqual([controls.peak, controls.passes, controls.effects], [3, 4, 4])
      assert.equal(controls.below.admitted, false)
      assert.equal(controls.below.counts.draw_passes, 0)
      assert.equal(controls.below.counts.upload_calls, 0)
      assert.equal(controls.normal.bytes, 3 * input.length)
      assert.equal(controls.normal.counts.download_calls, 1)
      assert.equal(controls.normal.counts.upload_calls, 1)
      assert.equal(controls.normal.counts.spatial_passes, 4)
      assert.deepEqual(Buffer.from(controls.normal.rgba, 'base64'), Buffer.from(input))
      const altered = Buffer.from(glowPixels(input, 16, 16, {}, 'hidden'))
      assert.notDeepEqual(altered, Buffer.from(input))
      assert.deepEqual(Buffer.from(controls.altered.rgba, 'base64'), altered)
      if (screenshots) await writeFile(join(screenshots, 'glow-controls.json'), JSON.stringify(controls, null, 2) + '\n')
    }
    if (screenshots) {
      const rgba = Buffer.concat(raw)
      await writeFile(join(screenshots, 'glow-parity.rgba'), rgba)
      await writeFile(join(screenshots, 'glow-receipts.json'), JSON.stringify({
        renderer: colorRenderer, glowFixtures, glows, rgbaSHA256: sha256(rgba)
      }, null, 2) + '\n')
    }
    console.log(`PASS ${colorRenderer} glow: ${raw.length} exact RGBA frames, alpha and edge oracle, scratch reuse`)
  }
  const glowStart = requests.length
  await visit('freej-live/examples/glow.html?renderer=' + colorRenderer, '#play')
  const glowLayout = await evaluate(`(() => {
    const box = document.querySelector('#output').getBoundingClientRect();
    return { x: box.left + box.width / 2, y: box.top + box.height / 2, width: box.width,
      viewport: innerWidth, height: innerHeight, dpr: devicePixelRatio,
      font: getComputedStyle(document.documentElement).fontSize, scroll: document.documentElement.scrollWidth,
      clientWidth: document.documentElement.clientWidth };
  })()`)
  assert.notEqual(glowLayout.width, 320)
  assert.equal(glowLayout.scroll, glowLayout.clientWidth)
  const haloPressed = () => evaluate("document.querySelector('#halo').getAttribute('aria-pressed')")
  const haloGreen = () => evaluate(`(() => {
    const pixel = document.querySelector('#output').getContext('2d').getImageData(147, 38, 27, 2).data;
    return pixel.reduce((sum, value, index) => sum + (index % 4 === 1 ? value : 0), 0);
  })()`)
  await colorClick('play')
  await until(async () => await colorStatus() === 'Playing')
  const enabled = await haloGreen()
  await screenshot('glow-enabled')
  const glowPointer = { x: glowLayout.x, y: glowLayout.y, button: 'left', clickCount: 1 }
  await call('Input.dispatchMouseEvent', {type: 'mousePressed', ...glowPointer})
  await call('Input.dispatchMouseEvent', {type: 'mouseReleased', ...glowPointer})
  assert.equal(await haloPressed(), 'false')
  const disabled = await until(async () => {
    const green = await haloGreen()
    return green + 10 < enabled ? green : false
  })
  await screenshot('glow-pointer-off')
  await colorClick('pause')
  assert.equal(await colorStatus(), 'Paused')
  const pausedGlow = await paint()
  await delay(120)
  assert.equal(await paint(), pausedGlow)
  await screenshot('glow-paused')
  await colorClick('play')
  await until(async () => await colorStatus() === 'Playing' && await paint() !== pausedGlow)
  await colorClick('stop')
  await colorClick('play')
  await until(async () => await colorStatus() === 'Playing')
  assert.equal(await haloPressed(), 'true')
  await until(async () => (await haloGreen()) > disabled + 10)
  await screenshot('glow-restarted')
  await colorClick('stop')
  await evaluate(`window.GlowTestWorker = Worker;
    window.Worker = class { constructor() { throw Error('Glow worker unavailable'); } };`)
  try {
    await colorClick('play')
    const expected = webglRequired ? 'FreeJ worker could not start.' : 'Glow worker unavailable'
    await until(async () => await colorStatus() === expected)
    assert.ok(await evaluate("document.querySelector('#status').getBoundingClientRect().bottom <= innerHeight"))
    await screenshot('glow-error')
  } finally { await evaluate('window.Worker = window.GlowTestWorker') }
  const glowRequests = [...new Set([...requests.slice(glowStart), ...await pageResources()])]
  for (const file of ['examples/glow.js', 'player.mjs'])
    assert.ok(glowRequests.includes(assetPath(file)), 'missing fingerprinted glow request for ' + file)
  if (screenshots) await writeFile(join(screenshots, 'glow-layout.json'), JSON.stringify({
    renderer: colorRenderer, layout: glowLayout, enabled, disabled, glowRequests
  }, null, 2) + '\n')
  console.log('PASS glow demo controls: visible halo, CSS-scaled pointer, pause/resume, restart and visible error')
  await verifyHdPaths()
  }
  }
} finally {
  socket?.close()
  if (physicalBrowser && browserEndpoint && browser.exitCode === null)
    await browserCommand('Browser.close').catch(() => {}) // The browser may close the socket before replying.
  if (browser.exitCode === null && browser.pid) {
    browser.kill()
    await once(browser, 'exit')
  }
  server.close()
  await rm(profile, { recursive: true, force: true, maxRetries: 3 })
}
