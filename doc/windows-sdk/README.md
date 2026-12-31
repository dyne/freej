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

Both render calls accept dimensions from 1 to 4096, integer rates from
1 to 240 fps and up to one day of frames. Each `run(0)` emits one frame.
Rendering stops at the requested count and fails if the show ends early.

## Use Vulkan for playback

`freej_play` and `freej_play_project` try Vulkan, Direct3D 12 and Direct3D 11, then fall back
to software. To require a driver, set `FREEJ_GPU` before starting your app.

```powershell
$env:FREEJ_GPU = 'vulkan'
.\bin\example.exe
Remove-Item Env:FREEJ_GPU
```

Use `auto`, `vulkan`, `direct3d12`, `direct3d11` or `off`. A forced driver
that cannot draw returns `FREEJ_ERROR`. Read `freej_error()` for details.
The driver scales and displays finished frames. Mixing, `freej_frames`,
`freej_render` and `freej_render_project` use the CPU.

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
and audio mix. Keep media paths relative to the project. To put a JavaScript
show on a Windows timeline, render the show to a movie first.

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
The [source repository](https://github.com/dyne/freej) contains the build
scripts. Use the revision for your release.
