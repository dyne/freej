import { strict as assert } from 'node:assert'
import { createHash } from 'node:crypto'
import { readFile } from 'node:fs/promises'

export const sha256 = bytes => createHash('sha256').update(bytes).digest('hex')

// Keep the generator, vector, source-over, filter and mixer in one scene.
const mixed = `
function scene(frame, time) {
  const bg = frame.generator('onecol0r', { p1: [1, 0, 0] });
  const ink = frame.vector(g => {
    g.color(0x20b0a080);
    g.fillRect(0, 0, 8, 8);
  });
  const moving = time >= 1 ? frame.filter(bg, 'builtin:invert0r') : bg;
  return time >= 2 ? frame.mix('xfade0r', [bg, moving], {p1: 1}) : frame.over(moving, ink);
}
`

export const deliveryScene = 'function scene(frame,t){return frame.vector(g => g.clear(0x123400ff + (1 + Math.round(t*60))*256))}'

export async function cpuReferences(readExample) {
  const golden = JSON.parse(await readFile(new URL('./cpu-reference.json', import.meta.url), 'utf8'))
  const sources = {
    mixed,
    vector: await readFile(new URL('./vector-parity.js', import.meta.url), 'utf8') +
      '\nfunction scene(frame) { return frame.vector(paintParity); }',
    bolt: await readExample('retained-svg.js'),
    emblem: await readExample('liquid-emblem.js')
  }
  return Object.entries(golden.scenes).map(([name, fixture]) => {
    const source = sources[name]
    assert.equal(sha256(source), fixture.sourceSha256, name + ' scene source')
    return { name, source, ...fixture }
  })
}

export function verifyReferenceFrame({ name, width, height, ticks }, index, size, digest) {
  const [seconds, , expected] = ticks[index]
  assert.equal(size, width * height * 4, `${name} tick ${index} at ${seconds}s RGBA8 length`)
  assert.equal(digest, expected, `${name} tick ${index} at ${seconds}s RGBA8 SHA-256`)
}

export function verifyDeliveryFrame(pixels, index, seconds, expectedIndex) {
  assert.equal(index, expectedIndex, 'delivery index')
  assert.equal(seconds, expectedIndex / 60, 'delivery timestamp')
  assert.equal(pixels.length, 8 * 8 * 4, 'delivery RGBA8 length')
  for (let offset = 0; offset < pixels.length; offset += 4) {
    assert.equal(pixels[offset], 0x12, 'delivery red channel')
    assert.equal(pixels[offset + 1], 0x34, 'delivery green channel')
    assert.equal(pixels[offset + 2], expectedIndex + 1, 'delivery blue channel')
    assert.equal(pixels[offset + 3], 0xff, 'delivery alpha channel')
  }
}
