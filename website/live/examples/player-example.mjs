import { createFreejPlayer } from '../player.mjs'

const choice = new URLSearchParams(location.search).get('renderer')
const renderer = ['auto', 'webgl2'].includes(choice) ? choice : 'cpu'

for (const button of document.querySelectorAll('[data-play]')) {
  const id = button.dataset.play
  const label = button.textContent
  const output = document.getElementById(id + '-status')
  let player
  button.onclick = () => {
    if (player) {
      player.stop()
      player = undefined
      button.textContent = label
      output.textContent = 'Stopped'
      return
    }
    output.textContent = 'Loading'
    button.textContent = 'Stop'
    player = createFreejPlayer(document.getElementById(id + '-output'), document.getElementById(id), {
      renderer,
      onFrame() {
        const status = player.rendererStatus()
        const message = status.selected === 'webgl2' ? 'Playing with WebGL 2 presentation' :
          status.message ? 'Playing on CPU. ' + status.message : 'Playing'
        if (output.textContent !== message) output.textContent = message
      },
      onError(error) {
        output.textContent = error.message
        player = undefined
        button.textContent = label
      }
    })
    player.play()
  }
}
