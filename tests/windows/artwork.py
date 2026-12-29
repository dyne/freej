"""Exercise the Windows host through live presentation and lossless headless show export."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

DRAWING = """
const w = get_width(), h = get_height();
const paint = new VectorLayer(w, h);
const geometry = new GeometryLayer(w, h);
const text = new TextLayer();
const source = new GeneratorLayer(32, 32, "builtin:test_pat_B");
const screen = new Screen();
for (const layer of [source, geometry, paint, text]) {
    if (!screen.add_layer(layer)) throw Error("attach");
    layer.start();
}
source.place({x: 0, y: 0, width: 32, height: 32, opacity: 1});
geometry.color(24, 42, 66, 255);
geometry.clear();
text.font("Segoe UI");
text.size(10);
text.color(255, 255, 255);
const [tw, th] = text.calculate_size("FreeJ");
text.print("FreeJ");
if (tw <= 0 || th <= 0 || text.w !== tw || text.h !== th) throw Error("text metrics");
text.set_position(35, 0);

let target;
paint.draw(p => {
    target = p;
    p.clear();
    p.color(240, 40, 60, 128);
    p.fillRect(40, 20, 6, 6);
});
const before = paint.rgba();
const offset = 21 * before.stride + 41 * 4;
if (before.pixels[offset + 3] !== 128) throw Error("straight alpha");
try { target.clear(); throw Error("target still live"); }
catch (error) { if (!String(error).includes("outside its callback")) throw error; }
try { paint.draw(p => { p.clear(); p.save(); }); throw Error("unbalanced drawing committed"); }
catch (error) { if (!String(error).includes("unbalanced")) throw error; }
if (paint.rgba().pixels[offset + 3] !== 128) throw Error("failed draw changed pixels");

const curve = paint.path().moveTo(33, 40).lineTo(63, 40);
for (let frame = 0; frame < 4; frame++) {
    paint.draw(p => {
        p.clear();
        p.color(240, 40, 60, 255);
        p.fillRect(39 + 5 * frame, 22, 4, 4);
        p.lineWidth = 2;
        p.stroke(curve, {end: frame / 3});
    });
    run();
}
quit();
"""


def check_window(executable, work, env, show, expected):
    import ctypes
    from ctypes import wintypes

    user = ctypes.windll.user32
    callback_type = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    user.EnumWindows.argtypes = [callback_type, wintypes.LPARAM]
    user.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user.GetWindowTextW.argtypes = [wintypes.HWND, wintypes.LPWSTR, ctypes.c_int]
    user.IsWindowVisible.argtypes = [wintypes.HWND]

    script = work / "desktop.js"
    script.write_text(show.replace("quit();", "run(); run(3); quit();"), encoding="utf-8")
    capture = work / "desktop.rgba"
    desktop_env = dict(env, SDL_VIDEO_DRIVER="windows", FREEJ_SHOW_CAPTURE=str(capture))
    with subprocess.Popen([executable, "-j", str(script)], cwd=work, env=desktop_env,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE) as process:
        visible = False

        @callback_type
        def inspect(window, _):
            nonlocal visible
            pid = wintypes.DWORD()
            user.GetWindowThreadProcessId(window, ctypes.byref(pid))
            if pid.value == process.pid and user.IsWindowVisible(window):
                title = ctypes.create_unicode_buffer(64)
                user.GetWindowTextW(window, title, len(title))
                visible |= title.value == "FreeJ"
            return True

        try:
            until = time.monotonic() + 8
            while time.monotonic() < until and process.poll() is None:
                user.EnumWindows(inspect, 0)
                if visible and capture.exists() and capture.stat().st_size:
                    break
                time.sleep(0.05)
            _, stderr = process.communicate(timeout=10)
        finally:
            if process.poll() is None:
                process.kill()
        assert process.returncode == 0 and visible and capture.is_file(), (visible, stderr)
        assert capture.read_bytes().startswith(expected), "Visible Win32 window presented unexpected frames"
    print("Win32 reported a visible FreeJ window and SDL presented the expected composed frames.")


def main():
    parser = argparse.ArgumentParser(__doc__)
    parser.add_argument("--freej", type=Path, required=True)
    parser.add_argument("--ffmpeg", type=Path, required=True)
    parser.add_argument("--repo", type=Path, required=True)
    parser.add_argument("--scratch", type=Path, required=True)
    parser.add_argument("--svg", action="store_true")
    parser.add_argument("--desktop", action="store_true", help="Also confirm a real Win32 window presents pixels")
    args = parser.parse_args()
    args.scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="FreeJ dessin é ", dir=args.scratch) as root:
        work = Path(root)
        executable = str(args.freej.resolve())
        env = dict(os.environ, SDL_VIDEO_DRIVER="invalid-for-headless", SDL_AUDIO_DRIVER="invalid-for-headless")

        def run(*command, code=0, extra_env=None):
            result = subprocess.run(command, cwd=work, env=dict(env, **(extra_env or {})),
                                    capture_output=True, timeout=25)
            assert result.returncode == code, (command, result.returncode, result.stderr)
            return result

        def decode(file):
            return run(str(args.ffmpeg.resolve()), "-v", "error", "-i", file, "-f", "rawvideo",
                       "-pix_fmt", "rgba", "-").stdout

        def render(script, width, height, fps, seconds, output, code=0):
            return run(executable, "edit", "render", "--show", script, "--size", str(width), str(height),
                       "--fps", str(fps), "--duration", str(seconds), "-o", output, code=code)

        parity = Path(__file__).with_name("drawing-parity.js").resolve()
        result = run(executable, "-j", str(parity),
                     extra_env=dict(SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy"))
        assert result.stdout.splitlines()[-1:] == [b"PASS"], result.stdout

        script = "dessin animé.js"
        (work / script).write_text(DRAWING, encoding="utf-8")
        movie = "animation é.mkv"
        render(script, 64, 48, 4, 1, movie)
        rgba = decode(movie)
        size = 64 * 48 * 4
        assert len(rgba) == 4 * size, len(rgba)
        for n in range(4):
            spot = n * size + (23 * 64 + 40 + 5 * n) * 4
            assert rgba[spot:spot + 4] == bytes((240, 40, 60, 255)), (n, rgba[spot:spot + 4])
        assert b"already exists" in render(script, 64, 48, 4, 1, movie, code=1).stderr
        failure = render(script, 64, 48, 4, 2, "short.mkv", code=1)
        assert b"ended before" in failure.stderr and not list(work.glob("short.mkv*"))

        # Decode the headless sheet and compare each tile with its rendered frame.
        def preview(frames, output, code=0):
            return run(executable, "edit", "preview", "--show", script, "--size", "64", "48",
                       "--fps", "4", "--frames", frames, "-o", output, code=code)

        sheet = "résumé.png"
        preview("0,2,3", sheet)
        pixels = decode(sheet)
        width = 3 * (80 + 4) + 4
        assert len(pixels) == width * (48 + 26 + 4) * 4
        for column, frame in enumerate((0, 2, 3)):
            for y in range(48):
                start = ((4 + y) * width + 12 + column * 84) * 4
                source = frame * size + y * 64 * 4
                assert pixels[start:start + 256] == rgba[source:source + 256], (column, y)
        preview("0", sheet, code=1)
        assert decode(sheet) == pixels
        for frames in ("0,0", "2,1", "0,", "1,4"):
            preview(frames, "failed.png", code=1)
            assert not list(work.glob("failed.png*"))

        # Live playback calls the same composition path and then updates the SDL
        # window surface. Its test tap records those presented pixels.
        capture = work / "live.rgba"
        live = DRAWING.replace("const w = get_width(), h = get_height();", "const w = 64, h = 48;")
        (work / script).write_text(live, encoding="utf-8")
        run(executable, "-j", script,
            extra_env={"SDL_VIDEO_DRIVER": "dummy", "FREEJ_SHOW_CAPTURE": str(capture)})
        assert capture.read_bytes() == rgba

        if args.desktop:
            check_window(executable, work, env, live, rgba)

        if args.svg:
            shutil.copyfile(args.repo / "doc/editor-demo/svg/bolt-washer.js", work / "bolt-washer.js")
            shutil.copyfile(args.repo / "website/live/examples/bolt-washer.svg", work / "bolt-washer.svg")
            render("bolt-washer.js", 320, 192, 24, 2, "bolt.mkv")
            pixels = decode("bolt.mkv")
            size = 320 * 192 * 4
            assert len(pixels) == 48 * size and pixels[:size] != pixels[24 * size:25 * size]
    print("Drawing, text, generator, live presentation, and headless FFV1 frame checks passed.")


if __name__ == "__main__":
    main()
