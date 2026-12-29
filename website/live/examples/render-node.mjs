import { readFile, writeFile } from 'node:fs/promises'
import { Writable } from 'node:stream'
import { WASI } from 'node:wasi'
import { createSceneRuntime } from '../scene-runtime.mjs'

const [input = new URL('./scene.js', import.meta.url), output = 'frame.rgba', timeOrCount = '1.25', rate, mode = 'render'] = process.argv.slice(2)
const width = 320, height = 192
const wasm = await WebAssembly.compile(await readFile(new URL('../freej-web.wasm', import.meta.url)))
const runtime = await createSceneRuntime(wasm, new WASI({ version: 'preview1', args: [], env: {} }))
runtime.load(await readFile(input, 'utf8'), width, height)
try {
  if (output === '--frames') {
    // Stream raw pictures only. Wait for stdout to accept each one before
    // drawing the next, even when the downstream encoder is slow.
    const writer = Writable.toWeb(process.stdout).getWriter()
    try {
      await runtime.renderFrames({ frames: Number(timeOrCount), fps: Number(rate), mode,
        write: pixels => writer.write(new Uint8Array(pixels.buffer, pixels.byteOffset, pixels.byteLength)) })
    } finally {
      writer.releaseLock()
    }
  } else {
    await writeFile(output, runtime.frame(Number(timeOrCount)))
    console.log(`Rendered ${width} × ${height} straight RGBA to ${output}`)
  }
} finally {
  runtime.close()
}
