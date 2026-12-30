import { renderFreejFrames } from '../player.mjs'

const width = 320, height = 192, frames = 12
const scene = { url: new URL('./procedural.js', import.meta.url).href }
const form = document.querySelector('form')
const canvas = document.querySelector('#output')
const preview = document.querySelector('#preview')
const renderer = document.querySelector('#renderer')
const mode = document.querySelector('#mode')
const rate = document.querySelector('#fps')
const status = document.querySelector('#status')
const start = document.querySelector('#start')
const stop = document.querySelector('#stop')
const rollback = document.querySelector('#rollback')
const file = document.querySelector('#file')
const download = document.querySelector('#download')
const parameters = new URLSearchParams(location.search)
let running, downloadURL

for (const [control, key] of [[renderer, 'renderer'], [mode, 'output'], [rate, 'fps']]) {
  const value = parameters.get(key)
  if ([...control.options].some(option => option.value === value)) control.value = value
}

function clearDownload() {
  if (downloadURL) URL.revokeObjectURL(downloadURL)
  downloadURL = undefined
  download.removeAttribute('href')
  file.hidden = true
}

async function run(event) {
  event.preventDefault()
  if (running) return
  const wantPreview = mode.value !== 'record'
  const wantRecording = mode.value !== 'preview'
  const requested = renderer.value
  const fps = Number(rate.value)
  const captured = []
  running = new AbortController()
  preview.hidden = !wantPreview
  clearDownload()
  rollback.hidden = true
  status.value = 'Rendering…'
  for (const control of [renderer, mode, rate, start]) control.disabled = true
  stop.disabled = false

  try {
    const result = await renderFreejFrames(scene, {
      width, height, canvas: wantPreview ? canvas : undefined, renderer: requested,
      fps, frames, mode: wantPreview ? 'live' : 'render', signal: running.signal,
      frameStatsLimit: frames,
      write: wantRecording ? (pixels, index, seconds) => {
        if (index !== captured.length || seconds !== index / fps || pixels.byteLength !== width * height * 4)
          throw Error('Recording frame order or dimensions changed.')
        captured.push(pixels)
      } : undefined,
    })
    if (wantRecording) {
      downloadURL = URL.createObjectURL(new Blob(captured, { type: 'application/octet-stream' }))
      download.href = downloadURL
      download.download = 'freej-' + width + 'x' + height + '-' + fps + 'fps.rgba'
      file.hidden = false
    }
    const recovery = wantPreview ? result.renderer.lastRecovery : undefined
    const counts = result.frameStats.totals
    // Pixel transfers count their byte lengths. The worker counts each WebGL
    // bitmap as a transfer without adding bytes.
    const bitmaps = counts.worker_transfer_calls - counts.worker_transfer_bytes / (width * height * 4)
    const fallback = wantPreview && (recovery || counts.fallbacks > 0)
    let route = ' on CPU'
    if (fallback) {
      if (bitmaps > 0 && bitmaps < result.completed) route = ' with mixed WebGL 2 and CPU fallback'
      else if (bitmaps > 0) route = ' on WebGL 2 with CPU fallback'
      else route = recovery ? ' with CPU recovery' : ' with CPU fallback'
    } else if (wantPreview && bitmaps > 0) route = ' on WebGL 2'
    const delivery = wantPreview && wantRecording ? 'Preview and recording'
      : wantPreview ? 'Preview' : 'Recording'
    status.value = delivery + ' complete' + route + ' · ' + result.completed + ' frames' +
      (recovery ? ' · ' + recovery.message : '')
    rollback.hidden = !fallback || requested === 'cpu'
  } catch (error) {
    status.value = running.signal.aborted ? 'Stopped' : error.cause?.message ?? error.message
    rollback.hidden = running.signal.aborted || requested === 'cpu'
  } finally {
    running = undefined
    for (const control of [renderer, mode, rate, start]) control.disabled = false
    stop.disabled = true
  }
}

form.addEventListener('submit', run)
stop.addEventListener('click', () => running?.abort())
rollback.addEventListener('click', () => {
  renderer.value = 'cpu'
  form.requestSubmit()
})
window.addEventListener('pagehide', () => {
  running?.abort()
  clearDownload()
})
