let keyEnabled = true

function scene(frame, seconds) {
  for (const event of frame.pointerEvents)
    if (event.type === 'click') keyEnabled = !keyEnabled

  const background = frame.vector(g => {
    g.color(0x192940ff)
    g.fillRect(0, 0, frame.width, frame.height)
    g.color(0x304b65ff)
    g.fillRect(0, 124, frame.width, frame.height - 124)
  })
  const input = frame.vector(g => {
    g.color(0x00ff00ff)
    g.fillRect(0, 0, frame.width, frame.height)
    g.circle_fill(160, 96, 52 + 8 * Math.sin(seconds * 2), 0xba5634ff)
    g.circle_fill(215, 72, 22, 0x4b8dbfff)
  })
  const cutout = keyEnabled ? frame.color('native:chroma-key', input, {
    key: [0, 1, 0], threshold: 0.08, softness: 0.19
  }) : input
  const bright = frame.color('native:brightness', cutout, { amount: 0.10 })
  const contrast = frame.color('native:contrast', bright, { amount: 1.25 })
  const grade = frame.color('native:saturation', contrast, { amount: 1.25 })
  return frame.over(background, grade)
}
