const payloadOperations = [
  'wasm_input_copy', 'wasm_output_copy', 'display_copy', 'worker_transfer',
  'display_delivery', 'writer', 'present', 'upload', 'download'
]
const countNames = [
  ...payloadOperations.flatMap(name => [name + '_calls', name + '_bytes']),
  'scene_calls', 'plugin_updates', 'dropped_presentations', 'draw_passes', 'composition_passes', 'color_passes', 'transition_passes',
  'generation_passes', 'spatial_passes', 'svg_rasters', 'svg_unpacks', 'svg_placement_passes',
  'texture_bytes', 'texture_peak_bytes', 'fallbacks'
]
const emptyCounts = () => Object.fromEntries(countNames.map(name => [name, 0]))

export function addFrameCount(target, key, amount) {
  const capacity = Number.MAX_SAFE_INTEGER - target[key]
  if (amount > capacity) {
    target[key] = Number.MAX_SAFE_INTEGER
    return true
  }
  target[key] += amount
  return false
}

// Keep a bounded prefix of completions and the most recent completion
// independently of the totals and the identities of in-flight frames.
export function createFrameStats(limit, route) {
  if (!Number.isInteger(limit) || limit < 0 || limit > 10000)
    throw new RangeError('frameStatsLimit must be an integer between 0 and 10000.')
  if (!limit) return null
  const totals = emptyCounts(), frames = []
  const tally = { observed_frames: 0, omitted_frames: 0 }
  const pending = new Set()
  let latest = null, overflow = false
  const add = (sample, name, amount = 1) => {
    if (sample && addFrameCount(sample.counts, name, amount)) sample.overflow = true
    if (addFrameCount(totals, name, amount)) overflow = true
  }
  return {
    begin(index, seconds, setupCounts) {
      const id = tally.observed_frames
      // A saturated identity remains unknown rather than aliasing a frame.
      const saturated = addFrameCount(tally, 'observed_frames', 1)
      overflow ||= saturated
      // Setup work already contributes to the lifetime totals before a frame
      // exists. Attribute it to the first requested frame without adding again.
      const sample = { id: saturated ? null : id, index, seconds,
        counts: Object.assign(emptyCounts(), setupCounts), overflow: false }
      pending.add(sample)
      return sample
    },
    add,
    payload(sample, name, bytes) {
      add(sample, name + '_calls')
      add(sample, name + '_bytes', bytes)
    },
    merge(sample, counts) {
      for (const name of countNames) {
        const amount = counts[name] ?? 0
        if (name === 'texture_peak_bytes') {
          sample.counts[name] = Math.max(sample.counts[name], amount)
          totals[name] = Math.max(totals[name], amount)
        } else add(sample, name, amount)
      }
    },
    finish(sample, outcome) {
      sample.outcome = outcome
      latest = sample
      pending.delete(sample)
      if (frames.length < limit) frames.push(latest)
      else if (addFrameCount(tally, 'omitted_frames', 1)) overflow = true
    },
    snapshot() {
      return structuredClone({ version: 1, route, ...tally, overflow, totals, frames, pending: [...pending], latest })
    }
  }
}
