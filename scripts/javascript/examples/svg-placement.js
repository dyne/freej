// FreeJ SDL viewport example. The SVG is rasterized once while its box moves.
const artwork = new LunaSvgLayer(96, 64)
if (!artwork.loadSVG(`<svg width="96" height="64">
  <g transform="translate(40 32)">
    <path d="M12 -4H36V4H12Z" fill="#f3b84b" transform="rotate(12 12 0)"/>
    <path d="M-19 0a19 19 0 1 0 38 0a19 19 0 1 0 -38 0 M-8 0a8 8 0 1 0 16 0a8 8 0 1 0 -16 0"
      fill="#39c0b9" fill-rule="evenodd"/>
  </g>
</svg>`) || !add_layer(artwork)) throw Error('Could not attach the SVG')

on_show_frame(() => {
  const { seconds } = show_time()
  artwork.placeRaster({
    x: 16 + Math.floor(52 * (1 + Math.sin(seconds * Math.PI))),
    y: 30, width: 144, height: 96, opacity: 230
  })
})
for (let i = 0; i < 180; ++i) run(0)
quit()
