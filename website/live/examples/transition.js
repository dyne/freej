const transitionModes = ['native:wipe-left', 'native:wipe-right', 'native:wipe-up',
  'native:wipe-down', 'native:luma-matte', 'native:crossfade']
let transitionMode = 0

function scene(frame, seconds) {
  for (const event of frame.pointerEvents)
    if (event.type === 'click') transitionMode = (transitionMode + 1) % transitionModes.length

  const first = frame.vector(g => {
    g.clear(0x261330ff)
    g.color(0x683552ff)
    g.fillRect(0, 115, 320, 77)
    g.color(0x904769ff)
    g.fillRect(0, 139, 320, 53)
    g.color(0xbe677aff)
    g.fillRect(0, 161, 320, 31)
    g.circle_fill(111, 84, 55, 0xf2a254ff)
    g.circle_fill(111, 84, 35, 0xfac870ff)
    g.color(0x261330ff)
    g.fillRect(59, 113, 104, 8)
  })
  const second = frame.vector(g => {
    g.clear(0x12263dff)
    g.color(0x1d526aff)
    g.fillRect(0, 115, 320, 77)
    g.color(0x27778aff)
    g.fillRect(0, 139, 320, 53)
    g.color(0x409899ff)
    g.fillRect(0, 161, 320, 31)
    g.circle_fill(210, 80, 52, 0xa2e4d7ff)
    g.circle_fill(233, 61, 43, 0x12263dff)
    g.circle_fill(93, 44, 4, 0xa2e4d7ff)
    g.circle_fill(139, 80, 3, 0xa2e4d7ff)
    g.circle_fill(269, 37, 3, 0xa2e4d7ff)
  })
  const mode = transitionModes[transitionMode]
  const reverse = Math.floor(seconds / 2) % 2 !== 0
  const [a, b] = reverse ? [second, first] : [first, second]
  const controls = { start: Math.floor(seconds / 2) * 2 + 0.25, duration: 1.5 }
  if (mode === 'native:luma-matte') controls.matte = frame.vector(g => {
    for (let x = 0; x < frame.width; x += 8) {
      const shade = Math.round(Math.abs(x - frame.width / 2) * 510 / frame.width)
      g.color((shade * 0x01010100 + 255) >>> 0)
      g.fillRect(x, 0, 8, frame.height)
    }
  })
  const moving = frame.transition(mode, a, b, controls)
  const lit = frame.color('native:brightness', moving, {amount: 0.04})
  return frame.over(first, lit, 0.92)
}
