// The web package prepends the XML from bolt-washer.svg.
const art = new SvgAsset(artwork)
const square = art.byId('square')
art.query('#bolt > .shank').rotate(12, 10, 0)
let selected = false

function scene(frame, seconds) {
  const placement = { x: 8 + Math.floor(12 * (1 + Math.sin(seconds * Math.PI))), y: 0 }
  for (const { type, x, y } of frame.pointerEvents) {
    if (type === 'click' && art.hitTestPlaced(x, y, placement) === square) {
      selected = !selected
      square.setFill(selected ? '#f2776b' : '#6271d9')
    }
  }
  return frame.svg(art, placement)
}
