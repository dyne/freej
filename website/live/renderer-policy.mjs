// Private report analyzer. The production worker supplies a capability probe
// only. Renderer qualification reports have no worker or player input channel.
const identityFields = ['build', 'runtime', 'driver', 'device', 'graph', 'output',
  'width', 'height', 'power', 'refresh', 'fps', 'quality', 'assets', 'provider']
const counterFields = ['warmup', 'measured', 'draws', 'gpuFrames', 'presents', 'completed',
  'fallbacks', 'displayDownloads', 'cpuMisses', 'gpuMisses']
const timingFields = ['cpuMedian', 'gpuMedian', 'cpuP95', 'gpuP95', 'singleCpuP95', 'singleGpuP95']
const verdict = (code, eligible = false) => ({ eligible, code })
const integer = value => Number.isSafeInteger(value) && value >= 0
const present = value => typeof value === 'string' && value.trim() !== '' && value.trim().toLowerCase() !== 'unknown'
const unavailable = 'WebGL 2 is available but has not qualified for automatic selection.'

function validIdentity(identity) {
  if (!identity || identity.output !== 'preview') return false
  return identityFields.every(field => {
    const value = identity[field]
    if (field === 'width' || field === 'height') return integer(value) && value > 0
    if (field === 'refresh') return Number.isFinite(value) && value > 0
    if (field === 'fps') return Number.isFinite(value) && value >= 1 && value <= 60
    if (field === 'assets' || field === 'provider')
      return typeof value === 'string' && /^[0-9a-f]{64}$/.test(value)
    return present(value)
  })
}

// The median is represented at twice its value to preserve an exact rational
// result with an even number of trials. Products stay exact at safe integers.
function twiceMedian(trials, key) {
  const values = trials.map(row => BigInt(row[key])).sort((a, b) => a < b ? -1 : a > b ? 1 : 0)
  return values[Math.floor((values.length - 1) / 2)] + values[Math.floor(values.length / 2)]
}

export function evaluateWebglQualification(environment, report) {
  if (environment?.gpuEnabled === false) return verdict('webgl2-disabled')
  if (environment?.policy === 'cpu') return verdict('webgl2-cpu-policy')
  if (environment?.graphSupported === false) return verdict('webgl2-graph-unsupported')
  if (!report) return verdict('webgl2-unqualified')
  if (environment?.adapter === 'software' || report.adapter === 'software') return verdict('webgl2-software')
  if (environment?.adapter !== 'hardware' || report.adapter !== 'hardware') return verdict('webgl2-adapter-unknown')
  if (report.physical !== true) return verdict('webgl2-hardware-unverified')
  if (report.version !== 1 || environment.policy !== 'auto' ||
      environment.gpuEnabled !== true || environment.graphSupported !== true ||
      !validIdentity(environment.identity) || !validIdentity(report.identity) ||
      !Array.isArray(report.trials) || report.trials.length < 3)
    return verdict('webgl2-incomplete')
  if (identityFields.some(key => environment.identity[key] !== report.identity[key]))
    return verdict('webgl2-stale-report')
  if (report.identity.quality !== 'exact-rgba8') return verdict('webgl2-incomplete')

  const { warmup, measured } = report.trials[0] ?? {}
  const ids = new Set()
  for (const [index, trial] of report.trials.entries()) {
    const [first, second] = index % 2 ? ['webgl2', 'cpu'] : ['cpu', 'webgl2']
    if (!trial || !present(trial.id) || ids.has(trial.id) ||
        !Array.isArray(trial.order) || trial.order.length !== 2 ||
        trial.order[0] !== first || trial.order[1] !== second ||
        !counterFields.every(key => integer(trial[key])) ||
        !timingFields.every(key => integer(trial[key]) && trial[key] > 0) ||
        trial.warmup < 60 || trial.measured < 600 ||
        trial.warmup !== warmup || trial.measured !== measured)
      return verdict('webgl2-incomplete')
    ids.add(trial.id)
    if (trial.disjoint !== false) return verdict('webgl2-disjoint')
    if (trial.noisy !== false) return verdict('webgl2-noisy')
    if (trial.fallbacks) return verdict('webgl2-fallback')
    if (trial.displayDownloads) return verdict('webgl2-downloads')
    if (trial.gpuFrames !== trial.measured || trial.presents !== trial.measured ||
        trial.completed !== trial.measured || trial.draws < trial.measured ||
        trial.cpuMisses > trial.measured || trial.gpuMisses > trial.measured)
      return verdict('webgl2-incomplete')
    if (trial.gpuMisses > trial.cpuMisses) return verdict('webgl2-deadlines')
    if (trial.pixelsExact !== true) return verdict('webgl2-pixels')
    if (trial.memoryStable !== true) return verdict('webgl2-memory')
    if (trial.recoveryVerified !== true) return verdict('webgl2-recovery')
  }

  const median = key => twiceMedian(report.trials, key)
  if (median('singleGpuP95') * 100n > median('singleCpuP95') * 105n ||
      (median('gpuMedian') * 100n > median('cpuMedian') * 85n &&
       median('gpuP95') * 100n > median('cpuP95') * 90n))
    return verdict('webgl2-slower')
  return verdict('qualified-benefit', true)
}

const explanations = {
  'webgl2-disabled': 'WebGL 2 is disabled by the current policy.',
  'webgl2-graph-unsupported': 'The current graph is outside automatic WebGL 2 coverage.',
  'webgl2-session-disabled': 'Automatic WebGL 2 is disabled for this session after a rendering failure.',
  'webgl2-slower': 'The measured WebGL 2 route did not meet the latency or CPU benefit requirements.',
  'webgl2-stale-report': 'The measurement describes a different browser, device, graph or operating condition.',
}

export function createWebglSelection() {
  let automationDisabled = false
  return {
    disableAutomation() { automationDisabled = true },
    select(requested, options = {}) {
      if (requested === 'cpu') return { selected: 'cpu', probeDraws: 0 }
      if (requested !== 'webgl2' && requested !== 'auto') throw new TypeError('Unknown renderer selection.')
      const { probe, environment, report } = options
      if (!probe?.ready || environment?.gpuEnabled === false) {
        const code = environment?.gpuEnabled === false ? 'webgl2-disabled' : probe?.code ?? 'webgl2-probe'
        const fallback = requested === 'auto'
        return { selected: fallback ? 'cpu' : null, fallback, code,
          message: probe?.message ?? explanations[code] ?? 'WebGL 2 is unavailable.', probeDraws: 0 }
      }
      if (requested === 'webgl2') return { selected: 'webgl2', probeDraws: 1 }

      const result = evaluateWebglQualification(environment, report)
      const code = automationDisabled ? 'webgl2-session-disabled'
        : result.eligible ? 'webgl2-unqualified' : result.code
      return { selected: 'cpu', code, message: explanations[code] ?? unavailable, probeDraws: 1 }
    },
  }
}
