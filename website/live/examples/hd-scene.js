let focus

function scene(frame) {
  for (const event of frame.pointerEvents)
    if (event.type === 'click') focus = event

  const field = frame.source(0xff011548)
  const dark = frame.solid(0x163448ff)
  const background = frame.over(dark, field, 0.3)
  const ink = frame.solid(0xffc478ff)
  const size = Math.round(frame.height / 12)
  const x = Math.round((focus?.x ?? frame.width / 2) - size / 2)
  const y = Math.round((focus?.y ?? frame.height / 2) - size / 2)
  return frame.blend('add', ink, background, 255, [x, y, size, size])
}
