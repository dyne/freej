let halo = true

function scene(frame, seconds) {
  for (const event of frame.pointerEvents)
    if (event.type === 'click') halo = !halo

  const background = frame.vector(g => {
    g.clear(0x101524ff)
    for (let y = 0; y < 192; y += 12) {
      const shade = 0x10 + Math.floor(y / 12)
      g.color((shade * 0x1000000 + (shade + 4) * 0x10000 + (shade + 18) * 256 + 255) >>> 0)
      g.fillRect(0, y, 320, 12)
    }
    g.color(0x3e52784a)
    for (let x = 16; x < 320; x += 16) g.fillRect(x, 0, 1, 192)
    for (let y = 16; y < 192; y += 16) g.fillRect(0, y, 320, 1)
    for (let i = 0; i < 38; ++i) {
      const x = (19 + i * 73) % 320
      const y = (11 + i * 47) % 192
      g.circle_fill(x, y, i % 7 === 0 ? 1.1 : 0.55, i % 7 === 0 ? 0xb9c9ebbb : 0x7d93bc96)
    }
  })

  const phase = seconds * 0.85
  const orbit = frame.vector(g => {
    g.color(0x86e9fbd0)
    g.setLineWidth(3.75)
    g.arc(160, 96, 53, -2.72, 0.38)
    g.stroke()
    g.color(0xfcbb81a8)
    g.setLineWidth(2)
    g.arc(160, 96, 40, 0.58, 3.18)
    g.stroke()
    g.circle_fill(160, 96, 14, 0x75b9bc8f)
    g.circle_fill(155, 92, 7, 0xcaffedae)
    g.circle_fill(160 + 53 * Math.cos(phase), 96 + 53 * Math.sin(phase), 6, 0xe9fdffff)
    g.circle_fill(160 + 40 * Math.cos(-phase + 2.2), 96 + 40 * Math.sin(-phase + 2.2), 4, 0xffe6c6d8)
  })
  return frame.over(background, frame.glow(orbit, {
    radius: 8, threshold: 174, spread: 72, gain: halo ? 255 : 0, color: 0x4bdaf2
  }))
}
