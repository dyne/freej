import { playFreej } from './player.mjs'

class FreejPlayer extends HTMLElement {
  #output
  #player

  connectedCallback() {
    const src = this.getAttribute('src')
    const scene = src ? { url: src } : this.querySelector('script[type="application/freej+javascript"]')
    const canvas = document.createElement('canvas')
    const fail = error => {
      const message = document.createElement('span')
      message.textContent = 'FreeJ: ' + error.message
      canvas.replaceWith(message)
      this.#output = message
    }
    this.#output = canvas
    this.append(canvas)
    if (!scene) return fail(new Error('Supply a scene with src or an inline script.'))
    canvas.width = this.getAttribute('width') ?? 320
    canvas.height = this.getAttribute('height') ?? 192
    try { this.#player = playFreej(canvas, scene, { onError: fail }) }
    catch (error) { fail(error) }
  }

  disconnectedCallback() {
    this.#player?.stop()
    this.#player = null
    this.#output.remove()
  }
}

if (!customElements.get('freej-player')) customElements.define('freej-player', FreejPlayer)
