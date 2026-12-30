import { sceneInputLimit } from './canvas-budget.mjs'

// The packaged player gets the exact mailbox space left after its reactor's
// bootstrap. Unbundled callers still enforce the mailbox size on raw bytes.
const hdSourceLimit = typeof FREEJ_HD_SCENE_SOURCE_LIMIT === 'undefined'
  ? sceneInputLimit : FREEJ_HD_SCENE_SOURCE_LIMIT

const sourceError = (reason = 'HD scene source exceeds its UTF-8 byte limit.') =>
  Object.assign(new RangeError(reason), { code: 'canvas-hd-source' })

function checkHdText(text) {
  if (text.length > hdSourceLimit) throw sourceError()
  // Every UTF-16 code unit encodes to at most three UTF-8 bytes.
  if (text.length * 3 > hdSourceLimit) {
    const target = new Uint8Array(hdSourceLimit)
    if (new TextEncoder().encodeInto(text, target).read !== text.length) throw sourceError()
  }
  return text
}

async function readHdText(response, signal) {
  if (!response.body) return ''
  const reader = response.body.getReader()
  const cancel = () => { reader.cancel(signal?.reason).catch(() => {}) }
  signal?.addEventListener('abort', cancel, { once: true })
  let finished = false
  try {
    signal?.throwIfAborted()
    // Measure the actual payload. Content-Length may be missing, compressed
    // or inaccurate. Never retain a list of arbitrary response chunks.
    const bytes = new Uint8Array(hdSourceLimit)
    let length = 0
    for (;;) {
      const { done, value } = await reader.read()
      signal?.throwIfAborted()
      if (done) break
      if (value.byteLength > hdSourceLimit - length) throw sourceError()
      bytes.set(value, length)
      length += value.byteLength
    }
    finished = true
    try { return new TextDecoder('utf-8', { fatal: true }).decode(bytes.subarray(0, length)) }
    catch { throw sourceError('HD scene source is not valid UTF-8.') }
  } finally {
    signal?.removeEventListener('abort', cancel)
    if (!finished) cancel()
    reader.releaseLock()
  }
}

export async function sceneSource(scene, signal, hd = false) {
  if ((hd && typeof scene?.getAttribute === 'function') || typeof scene?.textContent === 'string') {
    const url = scene.getAttribute('src')
    scene = url === null ? { text: scene.textContent } : { url }
  }
  const text = scene?.text
  if (typeof text === 'string' && scene.url === undefined) return hd ? checkHdText(text) : text
  if (text !== undefined || !scene?.url) throw new TypeError('Supply scene text or a scene URL.')
  const url = new URL(scene.url, document.baseURI)
  if (url.origin !== location.origin) throw new Error('Scene scripts must be served from the same origin.')
  const response = await fetch(url, { mode: 'same-origin', signal })
  if (!response.ok) throw new Error('Could not load scene (' + response.status + ').')
  return hd ? readHdText(response, signal) : response.text()
}
