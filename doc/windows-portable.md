# FreeJ for Windows x86-64

Run the versioned Inno Setup installer from the release. Setup installs
`bin/freej.exe` beside its DLLs for the current Windows user. The release
Setup is unsigned. The portable ZIP is available as a CI artifact.
Windows 10/11 x64 supplies the Windows APIs and Universal CRT. No compiler,
Python or FFmpeg executable is needed to play local inputs. Setup and the ZIP
include the frei0r DLLs under `bin/frei0r-1`.
`manifest.json` records every packaged file's SHA256; `provenance/runtime.json`
under this documentation directory records DLL imports, package versions,
licenses, static engine identities, patches and plugin inventory.

Setup also installs the FreeJ agent skill by default. Its entry point is
`%USERPROFILE%\.agents\skills\freej\SKILL.md`. Refresh your agent's skill
list or start a new session. The [Windows guide](windows.md) shows how the
agent can locate `freej.exe` without changing PATH.

Setup updates an unmodified skill in place. Move a manually installed or
customized `freej` directory aside before installing again. Uninstall keeps
edited and added files. Extracting the ZIP leaves your profile untouched.
Its copy of the skill is under `share\doc\freej\skills\freej`.

Run these PowerShell commands from your media directory, adjusting the package
path. Paths with spaces and Unicode are supported:

```powershell
$freej = 'C:\Apps\FreeJ 日本\bin\freej.exe'
& $freej --help
& $freej '.\base é.mkv'
& $freej '.\base é.mkv' '.\second 日本.mkv'
& $freej '.\base é.mkv' '.\overlay é.png'
& $freej '.\base é.mkv' '.\second 日本.mkv' '.\overlay é.png'
& $freej -j 'C:\Apps\FreeJ 日本\share\freej\show.js'
```

The first movie sets canvas size, playback duration and sound. SECOND starts at
50% opacity; PNG starts fully visible. Layers fit BASE preserving aspect ratio.
SECOND holds its last frame if it ends first. Close the window to stop early.
PNG is the qualified portable image format. Other optional SDL_image formats
are outside this ZIP's tested support. Video/audio codecs are those compiled
into the included FFmpeg libraries; hardware/vendor drivers are optional and
are not included. Software FFV1/PCM and ordinary supported local media require
no separately installed codecs.

The bundled `share/freej/show.js` is the same finite reference used on Linux and
Windows. It reads `base é.mkv`, `second 日本.mkv` and `overlay é.png` from the
current directory. Supply two movies at least sixteen seconds long with
dimensions divisible by eight in [8, 2048], and a same-sized RGBA PNG. The
reference fades SECOND, animates Brightness, then reveals the PNG. Only BASE
sound plays. Validation fixtures are delivered separately from this runtime.
For maintainers, `tests/windows/desktop-fixtures.py` generates those inputs
using a development Python and FFmpeg installation before the clean-PATH run.

See [the Windows guide](windows.md) for JavaScript layer APIs, timing,
lossless headless show export, and loading optional frei0r DLLs with
`FREI0R_PATH` and `--frei0r-info`. The bundled `share/freej/svg` example animates
retained SVG parts over a procedural drawing. Live shows open an SDL window.
Errors return 1. Normal completion and window close return 0.

GPU selection is CPU-only in this package: `--gpu=off` and `--gpu=auto`
retain playback, and `--gpu-info` reports the compiled driver set as `none`.
Forced Vulkan/Direct3D12/Metal and malformed GPU options return 2 before
playback. Offline shader assets do not change this boundary. GPU vendor DLLs
and shader compilers are unnecessary. See the qualification commands and
unavailable desktop capture matrix in `windows.md`.

SpiderMonkey is statically linked with its merged Rust/support archive, with
jemalloc disabled. It needs no external JS DLL, ICU data directory, startup
snapshot or engine scripts. Its system/compiler runtime dependencies are
recorded with the other imports. The installed show exercises the JS runtime
and discovers the packaged frei0r filter automatically.

FreeJ is covered by `COPYING`; authors are in `AUTHORS`. `licenses/mozjs` contains
Mozilla's root LICENSE, its configured readable `license.html`, original
coverage metadata and source license texts. The LICENSE reference to
`toolkit/content/license.html` refers to that installed HTML. `licenses/frei0r`
contains GPL terms and retained plugin copyright/license notices. Each dynamic
runtime package includes its supplied license texts when the SDK provides them;
`runtime.json` identifies packages with no supplied text and retains their
license identifiers and official source recipes. Exact source archive URLs and
SHA256 are retained in the engine locks/provenance; patches are included.
MSYS2 source recipes are linked by exact package identity in `runtime.json`.
Keep these notices and provenance with redistributed copies. The ZIP and Setup
carry the same runtime files. Publication and corresponding-source release
obligations are handled by the project's release process.

Maintainer build/stage commands (native UCRT64 development environment):

```powershell
cmake --build build-win --parallel 4
ctest --test-dir build-win --output-on-failure --no-tests=error
$env:FREEJ_WINDOWS_FREI0R_RELEASE = 'C:\Downloads\frei0r-VERSION_win64.zip'
cmake --install build-win --prefix stage-win
cmake --build build-win --target windows-portable-zip
cmake --build build-win --target win-installer
```

For local packaging, use the latest stable frei0r Windows x64 release ZIP.
The GitHub workflow selects and verifies the asset at packaging time.

Both packaging targets stage the same `freej` target into
`build-win/freej-VERSION-windows-x86_64`. The archive target creates a ZIP
and its `.zip.sha256`. The installer target uses Inno Setup 6.4.3 to create
`freej-VERSION-windows-x86_64-setup.exe`. Set `ISCC` to the full compiler
path if it is installed outside the default location.
Use a fresh stage after dependency changes: staging rejects stale DLLs.

## Verify the hosted archive on a physical desktop

Web-only pull requests skip Windows builds unless they change the shared
vector parity script or bolt washer SVG. New pushes to a pull request cancel
its superseded Windows run.

The Windows producer builds FreeJ and passes the complete native suite before
packaging. It verifies an exact cache match for the locked SpiderMonkey and
frei0r stages or builds them from source. Successful runs on `master` can seed
the stage cache. Nightly and manual runs rebuild both stages from source.
A fresh runner downloads the exact artifact IDs and tests the extracted
executable with a Windows-only PATH, including on pull requests.
Nightly, manual and master builds (including releases) also compile Setup.
On those runs the fresh runner checks the Setup digest,
installs into a path with spaces and Unicode, compares installed payload hashes
with the tested ZIP, exercises playback, and uninstalls. The release workflow
publishes that exact Setup file with its checksum. On Linux, PRs
and nightly runs cover shared-library compatibility. Release candidates run
the full CTest suite against the static musl executable in the release archive.
Routine pull requests defer the two compatibility CTest cases labeled `nightly`.
The workflows produce test artifacts for verification.

The producer summary records the versioned ZIP SHA256, GitHub artifact ID, outer
artifact digest and separate fixture artifact ID. GitHub wraps uploaded files
in an outer ZIP. Download and extract that wrapper first; the versioned inner
ZIP remains inert until its SHA256 matches both the producer job output and
`delivery.json`. The outer service digest and inner runtime digest are distinct.
Keep the exact checked inner ZIP for both the fresh-runner and desktop tests.
Artifacts expire after fourteen days; retain verified evidence before expiry.

Download the separate media artifact from the same run and attempt. Its
`fixture-delivery.json` digest must match the producer output and `delivery.json`;
verify every listed media file before playback. The producer prepares `smoke/`
and `desktop/` media separately from the runtime ZIP. `desktop/` contains
640x360, sixteen-second inputs, BASE at 440 Hz and SECOND at 1000 Hz.
Use the packaged `share/freej/show.js` for the desktop run, with `desktop/` as
the working directory. No fixture-generation tools are needed on that desktop.

After verifying the digest, extract the versioned ZIP into a new Unicode path
with spaces, for example `C:\FreeJ tests\日本 é archive`. Open PowerShell in the
separate desktop media directory and use absolute paths:

```powershell
$zip = 'C:\Downloads\freej-VERSION-windows-x86_64.zip'
Get-FileHash -Algorithm SHA256 -LiteralPath $zip
# Compare with the exact successful producer and fresh-runner proof first.
$exe = 'C:\FreeJ tests\日本 é archive\freej-VERSION-windows-x86_64\bin\freej.exe'
$show = 'C:\FreeJ tests\日本 é archive\freej-VERSION-windows-x86_64\share\freej\show.js'
$env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
$env:FREI0R_PATH = ''; $env:FREEJ_PLUGIN_PATH = ''
Remove-Item Env:SDL_VIDEO_DRIVER, Env:SDL_AUDIO_DRIVER, Env:SDL_VIDEODRIVER, Env:SDL_AUDIODRIVER -ErrorAction SilentlyContinue
& $exe -j $show
```

Run the show twice: close its SDL window while the script is still running,
then relaunch and let the complete fade, brightness animation and PNG reveal
finish normally.
Verify that only BASE sound is audible and continues through the animation;
check visible transitions against the reference's 25 fps timing and observe
prompt early close without hung processes. The fresh-runner smoke covers all four
positional examples, including two movies plus PNG to EOF. The earlier playback
qualification checks 640x360 and 1280x720 windows at 100% and 150% scaling;
repeating those positional/display cases is optional desktop troubleshooting.

Record the inner ZIP digest, package manifest digest, producer/fresh-runner run,
attempt/job/artifact IDs and source revision, fixture manifest digest, UTC times,
Windows build, CPU/architecture, display/scaling and audio endpoint. Retain
screenshots, observed sound/synchronization, normal exit statuses and early-close
results. Record any failure and keep that package out of release distribution.
Dummy-driver CI success alone does not establish visible or audible desktop
acceptance; the same-digest physical check is required before acceptance.
