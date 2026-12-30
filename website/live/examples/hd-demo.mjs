import { createFreejPlayer } from '../player.mjs'

const form = document.querySelector('form')
const width = document.querySelector('#width')
const height = document.querySelector('#height')
const renderer = document.querySelector('#renderer')
const play = document.querySelector('#play')
const pause = document.querySelector('#pause')
const stop = document.querySelector('#stop')
const status = document.querySelector('#status')
const canvas = document.querySelector('#output')
const source = { url: new URL('./hd-scene.js', import.meta.url) }
const requested = new URLSearchParams(location.search).get('renderer')
if (requested === 'webgl2') renderer.value = requested
let player

function update(message, state) {
  if (status.textContent !== message) status.textContent = message
  for (const control of [width, height, renderer]) control.disabled = Boolean(player)
  play.disabled = state === 'playing' || state === 'loading'
  pause.disabled = state !== 'playing'
  stop.disabled = !player
}

function failed(error) {
  player = undefined
  update(error.message, 'error')
}

form.onsubmit = event => {
  event.preventDefault()
  try {
    player ??= createFreejPlayer(canvas, source, {
      hd: true, width: width.valueAsNumber, height: height.valueAsNumber,
      renderer: renderer.value, pointer: true, fps: 12, onError: failed,
      onFrame() {
        const label = player.rendererStatus().selected === 'webgl2' ? 'WebGL 2' : 'CPU'
        update(`Playing on ${label} at ${canvas.width} × ${canvas.height}`, 'playing')
      }
    })
    update('Loading', 'loading')
    player.play()
  } catch (error) { failed(error) }
}

pause.onclick = () => {
  player.pause()
  update('Paused', 'paused')
}
stop.onclick = () => {
  player.stop()
  player = undefined
  update('Stopped', 'stopped')
}
window.addEventListener('pagehide', () => player?.stop(), { once: true })
