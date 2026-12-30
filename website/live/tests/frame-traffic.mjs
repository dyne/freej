import { strict as assert } from 'node:assert'

export function expectTraffic(actual, expected) {
  const zero = {
    wasm_input_copy_calls: 0, wasm_input_copy_bytes: 0,
    wasm_output_copy_calls: 0, wasm_output_copy_bytes: 0,
    display_copy_calls: 0, display_copy_bytes: 0,
    worker_transfer_calls: 0, worker_transfer_bytes: 0,
    display_delivery_calls: 0, display_delivery_bytes: 0,
    writer_calls: 0, writer_bytes: 0,
    present_calls: 0, present_bytes: 0,
    upload_calls: 0, upload_bytes: 0, download_calls: 0, download_bytes: 0,
    scene_calls: 0, plugin_updates: 0, dropped_presentations: 0, draw_passes: 0, composition_passes: 0, color_passes: 0,
    transition_passes: 0, generation_passes: 0, spatial_passes: 0, svg_rasters: 0, svg_unpacks: 0, svg_placement_passes: 0,
    texture_bytes: 0, texture_peak_bytes: 0, fallbacks: 0
  }
  assert.deepEqual(actual, { ...zero, ...expected })
}
