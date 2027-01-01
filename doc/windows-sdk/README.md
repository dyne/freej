# Embed FreeJ in a Windows app

Download `freej-VERSION-windows-x86_64-sdk.zip` from the
[FreeJ releases](https://github.com/dyne/freej/releases) and extract it.
The ZIP includes the runtime. You can skip Setup.

## Run the example

Open an **x64 Native Tools Command Prompt for Visual Studio** in the extracted
SDK directory. These commands build a C app, play a four-second animation,
then render it to a new file.

```bat
cl /Iinclude example.c lib\freej.lib /Fe:bin\example.exe
bin\example.exe
bin\example.exe demo.mkv
```

With MinGW-w64, use `gcc -Iinclude example.c -Llib -lfreej -o bin/example.exe`.
The app reads `show.js` from its working directory. Edit the script and run
the app again without recompiling.

## Use your own app

Add `include` to your header search path and link `lib\freej.lib` (MSVC)
or `lib\libfreej.dll.a` (MinGW). Copy the **contents of bin**, including
the runtime DLLs and `frei0r-1` directory, beside your 64-bit executable.
Keep the notices listed below with your distribution.

```c
#include "freej.h"
#include <stdio.h>

int main(void) {
    int status = freej_play("show.js");
    if (status == FREEJ_ERROR) fprintf(stderr, "%s\n", freej_error());
    freej_shutdown();
    return status == FREEJ_OK ? 0 : 1;
}
```

Call `freej_play` and `freej_play_project` on the main thread. Both open
a window and run the SDL event loop. The first
movie supplies live audio. If your app owns the event loop, use
`freej_frames` on a worker thread instead.

To render 100 frames of silent, lossless FFV1 video at 25 fps, replace the
play call with `freej_render("show.js", "demo.mkv", 320, 192, 25, 100)`.
Choose a new file each time.

## Draw into your own window

```c
static int draw(const uint8_t *rgba, int width, int height, int index, void *user) {
    /* Upload or copy width * height * 4 bytes here. */
    return 0;
}

/* Inside your app, before freej_shutdown() */
int status = freej_frames("show.js", 320, 192, 25, 100, draw, NULL);
```

The callback runs on the calling thread. Pixels are RGBA8, top row first,
with no row padding. Copy them before returning if you need them later.
Return zero for the next frame or nonzero to end with `FREEJ_STOPPED`.
Your app controls presentation timing. Frame `index` starts at zero and
its time in seconds is `index / (double)fps`.

Standalone render and frame requests accept dimensions from 1 to 4096,
integer rates from 1 to 240 fps and up to one day of frames. Each `run(0)`
emits one frame. Rendering stops at the requested count and fails if the
show ends early. Saved-project export takes dimensions and timing from the
project.

## Use Vulkan for playback

`freej_play` and `freej_play_project` try Vulkan, Direct3D 12 and Direct3D 11, then fall back
to software. To require a driver, set `FREEJ_GPU` before starting your app.

```powershell
$env:FREEJ_GPU = 'vulkan'
.\bin\example.exe
Remove-Item Env:FREEJ_GPU
```

Use `auto`, `vulkan`, `direct3d12`, `direct3d11` or `off`. If playback
cannot open a forced driver, read `freej_error()`. Set `FREEJ_GPU=off` for
software playback and composition.

With `FREEJ_GPU=vulkan`, an eligible standalone show can composite and
present clear frames on one Vulkan device. `freej_render` and
`freej_frames` use CPU composition for the indexed pixels they return.
Eligible saved-project playback and export can use Vulkan composition
when explicitly requested. CPU-rasterised titles and scripts can contribute
layers to that composition. See the [Windows GPU guide](https://github.com/dyne/freej/blob/master/doc/windows.md#use-vulkan-or-direct3d)
for eligibility, the 64 MiB editor budget and fallback diagnostics.

## Play or render a timeline

Pass a saved YAML or JSON project directly to the DLL. Try
`bin\example.exe cut.yaml cut.mkv` or use either call in your own app.

```c
int status = freej_play_project("cut.yaml");
```

```c
int status = freej_render_project("cut.yaml", "cut.mkv");
```

The player opens a version-2 timeline. Press Space to pause, R to reload
a saved change and Q to close. It stays open at the end. The render call
writes a new lossless movie using the project's size, frame rate, duration
and audio mix. Keep media paths relative to the project.

### Use a live script as a clip

Run `bin\example.exe --allow-scripts live.yaml live.mkv` from the SDK
directory. The example uses the same `show.js` as the standalone player.
Edit its `on_show_frame` callback and press R in the timeline player to
reload. FreeJ replays callbacks from frame zero when you seek backward.

The regular project calls block JavaScript. For a trusted project, including
any scripts it can load on reload, give permission on each call.

```c
int status = freej_play_project_ex("live.yaml", FREEJ_ALLOW_SCRIPTS);
if (status == FREEJ_OK)
    status = freej_render_project_ex("live.yaml", "live.mkv", FREEJ_ALLOW_SCRIPTS);
```

### Request H.264

```c
int status = freej_render_project_ex("live.yaml", "delivery.mkv",
                                     FREEJ_ALLOW_SCRIPTS | FREEJ_H264);
```

For a standalone show, use `freej_render_ex("show.js", "show.mkv", 320, 192, 25, 100, FREEJ_H264)`.
H.264 uses even dimensions and loses some detail. FreeJ tries Quick Sync,
NVENC, AMF and then software x264. Set `FREEJ_H264_ENCODER=libx264` to
require software encoding. A forced encoder failure is available through
`freej_error()`. See [encoder selection](https://github.com/dyne/freej/blob/master/doc/windows.md#encode-h264)
for the hardware encoder names and optional NV12 readback.

### Create an edit from a movie

Setup includes the editor. To make a four-second test project from a local
movie, run these commands in the SDK directory.

```powershell
$freej = Get-ItemPropertyValue 'HKCU:\Software\Dyne\FreeJ' -Name Executable
& $freej --gpu-info
& $freej edit create cut.yaml --video clip.mkv --duration 4 --fps 25
& $freej edit play cut.yaml
```

Add `--audio clip.mkv` to the create command to include the movie's sound.
See the [Windows timeline guide](https://github.com/dyne/freej/blob/master/doc/windows.md#play-and-edit-a-timeline)
for preview and export commands.

## Integration rules

- Use trusted [Windows JavaScript shows](https://github.com/dyne/freej/blob/master/doc/windows.md).
  The ZIP includes the same guide in `windows.md`. Paths are UTF-8.
  Relative paths, including media references, start in the process working
  directory. Browser `scene(frame, seconds)` scripts use a different API.
- Calls block. Run one operation at a time and keep exceptions inside your
  callback. On `FREEJ_ERROR`, read
  `freej_error()` on the same thread before the next call.
- Call `freej_shutdown()` once after the last operation, before unloading the
  DLL. SpiderMonkey cannot restart after shutdown.

## Licence and redistribution

FreeJ and the examples are licensed under the GNU GPL version 3 or later.
See `COPYING` and `AUTHORS`. The DLL uses the same licence as FreeJ.
When distributing a combined application, account for the GPL's licensing
and corresponding source requirements.

Keep `share` beside `bin` for the review font and its licence. Include the
notices in `licenses`, `btrack`, `lunasvg` (when included) and `provenance`.
The latter contains source pins, build patches, plugin records
and `runtime.json` with DLL owners, licences and MSYS2 source recipes.
Check `license_text_status` in that inventory. When the source package
provided no licence text, the inventory records the licence identifiers
and source recipe for that component.
The [source repository](https://github.com/dyne/freej) contains the build
scripts. Use the revision for your release.
