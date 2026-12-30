function scene(frame, seconds) {
  const background = frame.source(0xff183c70)
  const marker = frame.vector(g => {
    g.color(0x20dfa0cf)
    g.fillRect(frame.width / 4, frame.height / 4, frame.width / 2, frame.height / 2)
    g.color(0xff915aff)
    g.fillRect(0, frame.height / 3, 3, frame.height / 2)
  })
  const input = frame.over(background, marker)
  return frame.filter(input, Math.floor(seconds) % 2 ? 'sobel' : 'invert0r')
}
