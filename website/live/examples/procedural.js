let raster = false

function scene(frame, seconds) {
  for (const event of frame.pointerEvents)
    if (event.type === 'click') raster = !raster

  const checker = frame.source(0xff011548)
  const solid = frame.solid(0x15213cff)
  const section = Math.floor(seconds)
  const [first, second] = section % 2 ? [solid, checker] : [checker, solid]
  const blend = frame.transition('native:crossfade', first, second, {start: section, duration: 1})
  const light = frame.color('native:brightness', blend, {amount: 20 / 255})
  const background = frame.over(solid, light, 64 / 255)
  if (!raster) return background

  const unit = Math.max(2, Math.floor(frame.width / 16))
  const x = Math.floor(seconds * 48) % (frame.width - 3 * unit + 1)
  const y = Math.floor(frame.height / 2)
  const ink = frame.vector(g => {
    g.color(0xffc971ff)
    g.fillRect(x, y, 3 * unit, unit)
    g.color(0x5ef2d4ff)
    g.fillRect(x + unit, y - unit, unit, 3 * unit)
  })
  return frame.over(background, ink)
}
