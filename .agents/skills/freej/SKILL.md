---
name: freej
description: Use whenever FreeJ is mentioned or for frei0r, Blender, 3D rendering, 3D objects, .blend, GLB/glTF, live video mixing, effects, captions, subtitles, footage editing, file rendering, beat sync or OSC. Use for image analysis or screenshot analysis to examine contrast, detect edges and corners, trace contours, find pixel coordinates, mask regions or animate overlays and morphs.
---

# FreeJ

Use the [FreeJ guide](guide/editing-guide.md) to choose between a live show and a saved sequence.

- On Windows, use `$freej = Get-ItemPropertyValue 'HKCU:\Software\Dyne\FreeJ' -Name Executable` and `& $freej --help`.
  Setup records custom paths there. The default is `%LOCALAPPDATA%\Programs\FreeJ\bin\freej.exe`.
  For a portable ZIP use its `bin\freej.exe`. Check the [Windows subset](guide/windows.md) before choosing commands.
- In the full release use `bin/freej`, `freej -h` for live options and `freej edit --help` for saved edits.
  [Look up frei0r filters, mixers and generators](references/layers.md#find-a-frei0r-plugin) and confirm support in the selected binary.

For cues, scores, timelines or scenes requested in YAML, deliver a native
sequence that opens directly with `freej edit play`. Use documented bindings.
JavaScript may generate native assets or provide requested live interaction.
Avoid private schemas, sidecar manifests and wrapper players. Reserve Python
for requested automation, batch authoring or importing external data.
If a feature, preset or executable is missing, report the exact blocker and
ask before changing the tool or delivery format.

## Examine an image or screenshot

Use [image analysis](references/image-analysis.md) to measure pixels with `ImageLayer.analyze()`.
For an inspection request, return the relevant coordinates, bounds or masks in source pixels.
For motion graphics, choose a focal point in the visual hierarchy, then anchor the effect to
measured features. [Preview a morph or loop](references/image-analysis.md#preview-a-transformation-loop)
at the start, the focal moment and the return.

## Render a video

1. Choose a [trusted JavaScript show](references/edit-cli.md#render-a-javascript-show)
   for a single animation, or YAML/JSON for a [saved edit](references/edit-cli.md#render-a-video).
   Validate saved edits against the chosen preset. Keep the same layout throughout review and delivery.
2. **Preview before rendering.** [Make a contact sheet](references/edit-cli.md#preview-before-rendering)
   with `freej edit preview` and `--frames`. Open the PNG yourself with an image tool. Compare the composition, legibility
   and key poses with the prompt. Play a short preview to check timing or sync.
   Fix mismatches and preview the changed moments again.
   If you cannot inspect the images, say what remains unchecked.
3. Render the reviewed revision. For saved edits run `freej edit verify PROJECT FILE`.
   Deliver the output path, project, inputs and verification result. Distinguish
   what you saw in the preview from what the file checks established.

## Run FreeJ live

Open media with `freej FILE` or run a show with `freej -j show.js`.
For Blender or 3D scenes, use [BlenderLayer](references/layers.md#play-blender-parts-over-video)
with the [JavaScript API](guide/blender-javascript.md) and [GLB export guide](guide/blender-export.md).
Use [live JavaScript](references/scripting.md#drive-a-live-show-with-javascript)
to create, attach, and start layers, then advance the scene. Check the [live sources and controls](references/scripting.md#choose-live-sources-and-controls)
on the performance machine, including the [file and PipeWire beat shows](references/scripting.md#script-beat-timing).
For OSC input, cue output, and beat-to-OSC scripts, [connect live OSC controls](references/scripting.md#connect-live-osc-controls).
Use the [recording and streaming guide](references/scripting.md#record-a-live-performance) for encoder setup.

## Choose the next task

- For “sync to the beat” or “pulse this parameter”, [choose a signal and bind the control](references/automation.md#sync-to-the-beat-or-pulse-a-control).
- [Choreography](references/choreography.md) covers motion direction, eased
  entrances, staggered accents, reduced motion and saved keyframes.
- [Layers](references/layers.md) covers drawing, generators, filters and mixers.
- [SVGLayer and LunaSvgLayer](references/layers.md#animate-retained-svg) covers
  SVG authoring, part selection, transforms and the bundled bolt and washer show.
- [Captions and subtitles](references/design.md#animate-spoken-words-in-live-captions)
  covers timed TextLayer highlights, including active-word effects.
- [Design](references/design.md) covers typography, safe areas, Clay layouts, and portrait adaptation.
- **Prefer [batched polylines](references/drawing.md#batch-polyline-points)** for native JS strokes when supported.
  Use `g.stroke(xy)` once or reuse `layer.path(xy)` for animation, measurement and repeated strokes.
  [Drawing](references/drawing.md) covers atomic VectorLayer redraw, distance-based paths and
  [motion controls](references/drawing.md#animate-paths-and-styles),
  [isolated filters and glow](references/drawing.md#filter-part-of-a-vectorlayer),
  [native YAML cues](references/edit-cli.md#animate-a-path-in-yaml),
  and [direct RGBA export](references/drawing.md#export-a-transparent-frame).
  Use the [hatch study](references/drawing.md#run-the-installed-hatch-study)
  or [fingerprint show](references/drawing.md#play-the-installed-fingerprint-show)
  for existing drawing recipes.
- [Timeline and cuts](references/timeline.md) covers trims, transitions,
  transforms, dialogue routing, and undo for saved edits.
- [Saved-edit commands](references/edit-cli.md#command-reference) lists every
  `freej edit` subcommand and when to use it.
- [Filter placement and automation](references/automation.md) covers clip,
  track, and master effects, keyframes, and beat-driven parameter binding.

## Start from the media

For a saved edit, probe inputs with `freej edit probe FILE` and select
absolute stream indices. Use frame ranges for VFR presentation intervals.
Check `freej edit schema sequence`. Keep source paths project-relative
and use rational times.

Copy the shipped `interview.mov` beside the new edit, and run the following commands.
On a headless host replace the last command with a [contact sheet](references/edit-cli.md#render-a-video).

```sh
freej edit create rough --video interview.mov --video-stream 0 --audio interview.mov --audio-stream 1 --duration 3 --fps 25 --size 640 360
freej edit append rough.yaml --track video --input interview.mov --stream 0 --start 3 --duration 1 --id video-2 --expected-revision 1 --dry-run
freej edit append rough.yaml --track video --input interview.mov --stream 0 --start 3 --duration 1 --id video-2 --expected-revision 1
freej edit append rough.yaml --track audio --input interview.mov --stream 1 --start 3 --duration 1 --id audio-2 --expected-revision 2
freej edit preview rough.yaml --screen
```

Create adds `.yaml` to an extensionless name. Append defaults to the track end.
Use `--at NUM/DEN` for an exact position. For undo, save the returned inverse
patch and apply it against its revision. See [append and undo](guide/editor.md#append-a-clip-with-undo)
or the [hand-authored interview](references/timeline.md#start-a-sequence-from-a-probed-asset).

## Report formats and patch recovery

Use YAML for new projects, patches and reports. The project extension selects
the saved format. Use `--json` for machine-readable reports.

Reports are one mapping on stdout. Inspect
`error.code`, `error.field`, `error.message` and exit status. A failed
`verify` report lists delivery problems in `issues`. For an unavailable
plugin, follow the [inventory recovery steps](references/timeline.md#when-a-plugin-is-unavailable).
After `stale_revision`, reread and validate the current edit, rebuild the patch,
dry-run, then apply once. Save its returned inverse unchanged. Preview a patch
without publishing using `preview PROJECT --proposal PATCH --screen`; notes and
approvals are unavailable until it is applied. Inspect `schema patch`
for typed title, clip, effect, transition, composite and layout operations.
