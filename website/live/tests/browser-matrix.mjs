import { strict as assert } from 'node:assert'
import { execFileSync } from 'node:child_process'
import { readFile, writeFile } from 'node:fs/promises'
import { join } from 'node:path'
import { sha256 } from './cpu-reference.mjs'

// Test-only collection on the deployed worker. Logical pixel checks use
// separate runs, so canvas validation never enters a timed preview.
function matrixWorkload(name, width, fps) {
  const sources = {
    single: 'return frame.solid(0x15213cff);',
    moving: `const x = calls % (${width} - 29);
      const ink = frame.vector(g => {
        g.clear(0); g.color(0x13bff5a9); g.fillRect(x, 8, 29, 22);
        g.color(0xffa628ef); g.fillRect(x + 4, 17, 15, 25);
      });
      return frame.over(frame.over(frame.source(0xff000049), ink, .75), frame.source(0xff000bd3 + calls), .25);`,
    svg: `return frame.over(frame.solid(0x15213cff),
      frame.svg(art, {x: calls % (${width} - 32), y: 8, width: 32, height: 24}));`,
    procedural: `const input = frame.source(0xff000049);
      const faded = frame.transition('native:crossfade', input, frame.solid(0x15213cff), {start: 0, duration: 1});
      const bright = frame.color('native:brightness', faded, {amount: .125});
      const contrast = frame.color('native:contrast', bright, {amount: 1.25});
      return frame.color('native:brightness', contrast, {amount: -.25});`,
    barrier: `const input = frame.source(0xff000049 + calls);
      const changed = frame.filter(input, 'brightness', {p1: .6});
      return frame.color('native:brightness', changed, {amount: .125});`,
    writer: `return frame.over(frame.source(0xff000011), frame.source(0xff00001f + calls), .5);`,
  }
  if (!sources[name]) throw Error('Unknown workload ' + name)
  const svg = name === 'svg' ? `const art = new SvgAsset('<svg width="32" height="24"><rect width="32" height="24" fill="#204060"/><circle cx="16" cy="12" r="8" fill="#df4113"/></svg>');` : ''
  return `${svg}
let calls = 0;
function scene(frame, seconds) {
  if (seconds !== calls++ / ${fps}) throw Error('Unmatched scene tick');
  ${sources[name]}
}`
}

async function collectMatrixRun(url, options) {
  const { mode, source, width, height, output, fps, warmup, measured, validate, hd, pressure } = options
  const script = URL.createObjectURL(new Blob([`
    import ${JSON.stringify(new URL(url, location.href).href)};
    const gl = WebGL2RenderingContext.prototype;
    const original = self.postMessage.bind(self);
    let device, stats, memory;
    const instantiate = WebAssembly.instantiate;
    WebAssembly.instantiate = async function(...args) {
      const result = await instantiate.apply(this, args);
      memory = (result.instance ?? result).exports.memory;
      return result;
    };
    function observe(name, observe) {
      const method = gl[name];
      gl[name] = function(...args) {
        const result = method.apply(this, args);
        observe.call(this, result, args);
        return result;
      };
    }
    function collect() {
      return {draws:0, compositions:0, fences:0, completed:0, reads:0, uploadBytes:0, readBytes:0};
    }
    stats = collect();
    observe('drawArrays', function() {
      if (!device) {
        const ext = this.getExtension('WEBGL_debug_renderer_info');
        device = {renderer: ext && this.getParameter(ext.UNMASKED_RENDERER_WEBGL),
          vendor: ext && this.getParameter(ext.UNMASKED_VENDOR_WEBGL),
          driver: this.getParameter(this.VERSION), shading: this.getParameter(this.SHADING_LANGUAGE_VERSION)};
      }
      stats.draws++;
      if (this.getParameter(this.DRAW_FRAMEBUFFER_BINDING)) stats.compositions++;
    });
    let lastFence;
    observe('fenceSync', function(result) { if (result) { stats.fences++; lastFence = result; } });
    observe('clientWaitSync', function(status, args) {
      if (args[0] === lastFence && (status === this.ALREADY_SIGNALED || status === this.CONDITION_SATISFIED))
        stats.completed++;
    });
    observe('texSubImage2D', function(_result, args) { stats.uploadBytes += args[8].byteLength; });
    observe('readPixels', function(_result, args) {
      stats.reads++; stats.readBytes += args[2] * args[3] * 4;
    });
    self.postMessage = (data, ...transfers) => {
      original({...data, observed: stats, device, wasmBytes: memory?.buffer.byteLength}, ...transfers);
      stats = collect();
    };
  `], { type: 'text/javascript' }))
  const worker = new Worker(script, { type: 'module' })
  const canvas = new OffscreenCanvas(width, height)
  const ctx = canvas.getContext('2d', { willReadFrequently: validate })
  ctx.globalCompositeOperation = 'copy'
  const display = output !== 'export'
  const ownedPixels = output !== 'preview'
  const delay = ms => new Promise(resolve => setTimeout(resolve, ms))
  const promiseTimeout = response => {
    const timer = setTimeout(() => response.reject(Error('Matrix worker reply timed out')), 15000)
    return response.promise.finally(() => clearTimeout(timer))
  }
  function request(message, expected) {
    const response = Promise.withResolvers()
    worker.onmessage = ({ data }) => {
      if (data.type !== expected) response.reject(Error(data.message ?? 'Expected worker ' + expected))
      else response.resolve(data)
    }
    worker.onerror = event => response.reject(Error(event.message))
    worker.postMessage(message)
    return promiseTimeout(response)
  }
  const ns = ms => Math.round(ms * 1e6)
  const digest = async bytes => Array.from(new Uint8Array(await crypto.subtle.digest('SHA-256', bytes)),
    byte => byte.toString(16).padStart(2, '0')).join('')
  try {
    let selection
    if (mode !== 'cpu') {
      selection = await request({ type: 'select-renderer', renderer: mode === 'auto' ? 'auto' : 'webgl2',
        width, height, hd }, 'renderer')
      if (!selection.selected) return { unsupported: selection.code, message: selection.message }
      if (mode === 'auto' && selection.selected !== 'cpu')
        throw Error('Software unexpectedly granted automatic WebGL eligibility')
    }
    const ready = await request({ type: 'load', source, width, height, hd, frameStats: true }, 'ready')
    const frames = [], hashes = []
    const period = 1000 / fps
    let epoch = performance.now(), phaseStart = 0
    let writerIndex = 0, consumed
    for (let index = 0; index < warmup + measured; index++) {
      if (index === warmup) { epoch = performance.now(); phaseStart = index }
      const release = epoch + period * (index - phaseStart)
      if (!validate && display) {
        while (performance.now() < release) await delay(Math.max(1, release - performance.now()))
      }
      const begin = performance.now()
      const frameId = index + 1, seconds = index / fps
      const result = await request({ type: 'frame', frameId, seconds,
        outputs: { display, ownedPixels } }, 'frame')
      if (result.frameId !== frameId || !result.counts)
        throw Error('Missing indexed frame or actual worker counters')
      const observed = result.observed
      if (display && result.bitmap) {
        try { ctx.drawImage(result.bitmap, 0, 0) } finally { result.bitmap.close() }
      } else if (display && result.displayPixels) {
        ctx.putImageData(new ImageData(result.displayPixels, width, height), 0, 0)
      } else if (display) throw Error('Absent preview consumer')
      const service = performance.now()
      if (ownedPixels) {
        if (writerIndex !== index || result.pixels?.byteLength !== width * height * 4)
          throw Error('Absent or reordered writer bytes')
        // One ordered, bounded callback. Pressure is deliberate timer blocking
        // in this test sink. Encoding and disk completion are separate lanes.
        if (pressure && index % 4 === 1 && !validate) await delay(22)
        consumed = result.pixels
        writerIndex++
      }
      const complete = performance.now()
      const sinceRelease = display ? ns(complete - release) : null
      if (validate) {
        const visual = display ? await digest(ctx.getImageData(0, 0, width, height).data) : null
        const logical = ownedPixels ? await digest(consumed) : null
        hashes.push({ index, seconds, visual, logical })
      } else {
        const counts = result.counts
        if (counts.scene_calls !== 1) throw Error('Scene evaluation count changed')
        if (observed.draws !== counts.draw_passes ||
            observed.compositions < counts.composition_passes ||
            observed.readBytes !== counts.download_bytes || observed.uploadBytes !== counts.upload_bytes ||
            observed.fences !== observed.completed || observed.completed > 1)
          throw Error('Worker counters disagree with WebGL calls: ' + JSON.stringify({observed, counts}))
        frames.push({ index, warmup: index < warmup, clock_disjoint: false,
          cpu_ns: null, service_ns: ns(service - begin), completion_ns: ns(complete - begin),
          release_to_completion_ns: sinceRelease, miss: display ? sinceRelease * fps > 1e9 : null,
          elapsed_ns: ns(complete - epoch), draws: observed.draws, compositions: observed.compositions,
          preview_calls: Number(display), gpu_presents: Number(Boolean(result.bitmap)),
          completed_gpu: observed.completed,
          fallback: Number(Boolean(result.recovery) || counts.fallbacks > 0),
          recovery_code: result.recovery?.code ?? (counts.fallbacks ? 'cpu-graph-fallback' : null),
          upload_bytes: observed.uploadBytes, download_bytes: observed.readBytes,
          host_bytes: result.memory?.host?.hostPeakBytes ?? result.wasmBytes ?? null,
          device_bytes: result.resources?.textureBytes ?? 0, written: Number(ownedPixels),
          worker: counts, device: result.device })
      }
    }
    const closed = await request({ type: 'close' }, 'closed')
    return { frames, hashes, selection: selection ?? null, ready: ready.memory ?? null,
      device: closed.device ?? null }
  } finally {
    worker.terminate()
    URL.revokeObjectURL(script)
  }
}

export async function runBrowserMatrix({ root, base, assets, assetPath, matrixFile, matrixRevision,
  matrixWorker, matrixVariants, browserPid, version, evaluate }) {
  const tickHz = Number(execFileSync('getconf', ['CLK_TCK'], { encoding: 'utf8' }).trim())
  const matrix = { schema: 2, source: root, runtime: version, physical: false, groups: [] }
  const asset = sha256(await readFile(join(root, 'freej-live', 'freej-web.wasm')))
  const shader = sha256(matrixWorker)
  const provider = sha256(JSON.stringify(assets))
  const count = Number(process.env.FREEJ_BROWSER_MATRIX_SAMPLES ?? 8)
  const warmup = Number(process.env.FREEJ_BROWSER_MATRIX_WARMUP ?? 3)
  const repeat = Number(process.env.FREEJ_BROWSER_MATRIX_REPEATS ?? 2)
  if (![count, warmup, repeat].every(n => Number.isInteger(n) && n > 0) || count > 10000 || warmup > 10000 || repeat > 10)
    throw Error('Matrix count, warmup and repeats must be bounded positive integers')
  const smoke = process.env.FREEJ_BROWSER_MATRIX_SMOKE === '1'
  matrix.trials = repeat
  matrix.cohort_count = smoke ? 1 : 54
  await writeFile(matrixFile, JSON.stringify(matrix, null, 2) + '\n', { flag: 'wx' })

  // Chromium process CPU ticks include worker, software rasterizer and
  // browser overhead for the invocation. No per-frame CPU clock is exposed.
  async function chromeCpu() {
    const pairs = execFileSync('ps', ['-e', '-o', 'pid=,ppid='], { encoding: 'utf8' })
      .trim().split('\n').map(line => line.trim().split(/\s+/).map(Number))
    const pids = new Set([browserPid])
    for (let changed = true; changed;) {
      changed = false
      for (const [pid, parent] of pairs) if (pids.has(parent) && !pids.has(pid)) {
        pids.add(pid)
        changed = true
      }
    }
    const cpu = new Map()
    for (const pid of pids) {
      try {
        const stat = await readFile('/proc/' + pid + '/stat', 'utf8')
        const values = stat.slice(stat.lastIndexOf(')') + 2).trim().split(/\s+/)
        cpu.set(pid, Number(values[11]) + Number(values[12]))
      } catch (error) {
        if (error.code !== 'ENOENT' && error.code !== 'ESRCH') throw error
      }
    }
    return cpu
  }

  async function measure(options, mode, validate) {
    const url = mode === 'presentation' || mode === 'unfused'
      ? base + 'freej-live/matrix-' + mode + '.mjs' : assetPath('worker.mjs')
    const argumentsJSON = JSON.stringify({ ...options, mode, validate,
      warmup: validate ? 0 : warmup, measured: validate ? 4 : count })
    const before = validate ? null : await chromeCpu()
    const result = await evaluate(`(${collectMatrixRun})(${JSON.stringify(url)},${argumentsJSON})`, 1800000)
    if (before) {
      const after = await chromeCpu()
      result.process_cpu_ns = [...before.keys()].every(pid => after.has(pid))
        ? Math.round([...after].reduce((sum, [pid, v]) => sum + v - (before.get(pid) ?? 0), 0) * 1e9 / tickHz)
        : null
    }
    return { ...result, workerSha: sha256(matrixVariants.get(url) ?? matrixWorker) }
  }

  const workloads = smoke ? [['procedural', 320, 192]] : [
    ...['single', 'moving', 'svg', 'procedural', 'barrier', 'writer'].map(name => [name, 320, 192]),
    ['moving', 640, 480], ['single', 1280, 720], ['procedural', 1920, 1080],
  ]
  for (const [workload, width, height] of workloads) {
    for (const [output, fps] of smoke ? [['preview', 60]] : [
      ['preview', 30], ['preview', 60], ['export', 30], ['export', 60], ['combined', 30], ['combined', 60],
    ]) {
      const options = { source: matrixWorkload(workload, width, fps), width, height, output,
        fps, hd: width >= 1280, pressure: workload === 'writer' }
      if (options.hd && ['svg', 'moving', 'barrier'].includes(workload))
        throw Error('Matrix graph uses a CPU-only HD exclusion')
      const modes = ['cpu', 'presentation', 'gpu', 'unfused', 'fused', 'auto']
      const validated = new Map()
      for (const mode of modes) validated.set(mode, await measure(options, mode, true))
      const oracle = validated.get('cpu').hashes
      assert.equal(oracle.length, 4)
      const contexts = [...validated.values()].map(result => result.device?.renderer).filter(Boolean)
      const device = contexts[0]
      if (device) {
        assert.ok(/swiftshader/i.test(device), 'software matrix must observe SwiftShader')
        assert.ok(contexts.every(item => item === device), 'mismatched renderers in one cohort')
      }
      // Verify exact expected color in the shared opaque 320×192 control.
      if (workload === 'single' && width === 320) {
        const pixel = Buffer.from([21, 33, 60, 255])
        const packed = Buffer.alloc(width * height * 4).fill(pixel)
        for (const hash of oracle) assert.equal(hash.visual ?? hash.logical, sha256(packed))
      }
      for (const [mode, result] of validated) if (!result.unsupported)
        assert.deepEqual(result.hashes, oracle, 'pixel parity ' + [workload, mode, output, fps].join('/'))
      const identity = {
        backend: 'webgl2', runtime: version.product, commit: matrixRevision, artifact: asset,
        assets: sha256(options.source), shaders: shader, provider,
        workload, width, height, quality: 'exact-rgba8', output, fps, warmup, measured: count,
        physical: false, power: null, scanout_ns: null, refresh_hz: null,
        memory_basis: options.hd ? 'HD host ledger and device textures' : 'WASM linear memory and device textures',
      }
      for (let trial = 0; trial < repeat; trial++) {
        const collected = new Map()
        const order = trial % 2 === 0 ? modes : [...modes].reverse()
        for (const mode of order) {
          const validation = validated.get(mode)
          if (validation.unsupported) {
            assert.notEqual(mode, 'cpu')
            collected.set(mode, { ...identity, mode, status: 'unsupported', reason: validation.unsupported,
            observation: { assets: identity.assets, probe: null, adapter: 'unknown', worker_sha256: validation.workerSha } })
            continue
          }
          const result = await measure(options, mode, false)
          assert.ok(!result.unsupported, 'runtime admission changed after validation')
          assert.deepEqual(result.device, validation.device)
          assert.equal(result.workerSha, validation.workerSha)
          const samples = result.frames.slice(warmup)
          const selected = samples.some(f => f.fallback) ? 'fallback'
            : samples.every(f => f.compositions > 0) ? (['fused', 'unfused'].includes(mode) ? mode : 'gpu')
            : samples.every(f => f.draws > 0) ? 'presentation' : 'cpu'
          const reason = selected === 'cpu' && mode !== 'cpu'
            ? result.selection?.code ?? (output === 'export' ? 'writer-only-cpu' : 'no-gpu-commands') : null
          collected.set(mode, { ...identity, mode, selected, status: 'measured', reason,
            pixels: true, recovery: null, memory_stable: null, noisy: null, process_cpu_ns: result.process_cpu_ns,
            frames: result.frames, validation: validation.hashes,
            observation: { assets: identity.assets, probe: result.device, selection: result.selection,
              adapter: result.device ? 'software' : 'unknown', worker_sha256: result.workerSha } })
        }
        matrix.groups.push({ trial, order, reference: collected.get('cpu'),
          candidates: modes.slice(1).map(mode => collected.get(mode)) })
      }
      await writeFile(matrixFile, JSON.stringify(matrix, null, 2) + '\n')
      console.log('PASS matrix cohort ' + [workload, width + 'x' + height, output, fps].join('/'))
    }
  }
}
