# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import json
import os
from pathlib import Path
import queue
import signal
import subprocess
import tempfile
import threading
import time


def fixture(root, name, color, stop=False):
    script = root / (name + ".js")
    stop_code = "if (t.frame === 1) { quit(); return; }" if stop else ""
    script.write_text(f"""
        if (globalThis.realmUsed) throw Error("show clip realm was reused");
        globalThis.realmUsed = true;
        const layer = new GeometryLayer(16, 16);
        add_layer(layer); layer.start();
        let next = 0;
        on_show_frame(() => {{
            const t = show_time();
            if (t.frame !== next++ || t.num !== t.frame || t.den !== 25)
                throw Error("clip tick clock changed");
            echo("TICK {name} " + t.frame);
            {stop_code}
            layer.draw(g => g.clear({color} + t.frame * 0x10000000));
        }});
    """, encoding="utf-8")
    return script


def project(root, name, asset, sampling):
    def time(num, den=1):
        return {"num": num, "den": den}

    doc = {
        "format": "freej-edit", "version": 2, "id": name, "revision": 1,
        "canvas": {"width": 16, "height": 16}, "cadence": time(25),
        "audio": {"sample_rate": 48000, "channels": 1},
        "assets": [{"id": "ink", "kind": "show", "width": 16, "height": 16, "path": asset.name}],
        "tracks": [{"id": "picture", "kind": "video"}],
        "clips": [{"id": "clip", "asset": "ink", "track": "picture", "stream": 0, "at": time(0),
                   "range": {"unit": "time", "start": time(0), "end": time(4, 25)},
                   "fade_in": time(0), "fade_out": time(0),
                   "transform": {"fit": "fit", "rotation": 0, "crop": None, "sampling": sampling}}],
    }
    path = root / (name + ".json")
    path.write_text(json.dumps(doc), encoding="utf-8")
    return path


def cancellation(exe, root, env):
    script = root / "blocked.js"
    script.write_text("""
        on_show_frame(() => {
            echo("CALLBACK_BLOCKED");
            while (true) {}
        });
    """, encoding="utf-8")
    with subprocess.Popen([exe, "--show-ticks-blocked", script], cwd=root, env=env, text=True,
                          stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                          stderr=subprocess.STDOUT) as child:
        messages = queue.Queue()
        def drain():
            for line in child.stdout:
                messages.put(line.rstrip())
            messages.put(None)

        reader = threading.Thread(target=drain)
        reader.start()
        observed = []
        try:
            while True:
                line = messages.get(timeout=5)
                assert line is not None, observed
                observed.append(line)
                if line == "CALLBACK_BLOCKED":
                    break
            child.stdin.write("cancel\n")
            child.stdin.flush()
            assert child.wait(timeout=5) == 0, observed
        finally:
            child.stdin.close()
            if child.poll() is None:
                child.kill()
                child.wait(timeout=5)
            reader.join(timeout=5)
            assert not reader.is_alive(), "capture thread did not settle"
        while not messages.empty():
            observed.append(messages.get_nowait())
        assert observed.count("CALLBACK_BLOCKED") == 1 and "SHOW_TICKS_PASS" in observed, observed
        print("PASS cancelled an entered JS callback and settled its owner")


def interrupt_cli(command, root, env, phase, status, staging=None):
    stdout, stderr = root / f"{phase}.stdout", root / f"{phase}.stderr"
    with stdout.open("wb") as out, stderr.open("wb") as err:
        with subprocess.Popen(command, cwd=root, env=env, stdout=out, stderr=err) as child:
            try:
                deadline = time.monotonic() + 5
                while b"RENDER_SHOW_ENTERED" not in stderr.read_bytes():
                    assert child.poll() is None and time.monotonic() < deadline, stderr.read_bytes()
                    time.sleep(0.01)
                if staging:
                    assert list(root.glob(staging)), "operation never created its staged output"
                child.send_signal(signal.SIGINT)
                try:
                    assert child.wait(timeout=5) == status, (stdout.read_bytes(), stderr.read_bytes())
                except subprocess.TimeoutExpired as failure:
                    raise AssertionError(f"SIGINT did not settle entered {phase} JavaScript") from failure
            finally:
                if child.poll() is None:
                    child.kill()
                    child.wait(timeout=5)
    if staging:
        assert not list(root.glob(staging)), phase
    if status == 2:
        assert json.loads(stdout.read_text())["error"]["code"] == "interrupted", stdout.read_text()


def render_cancellation(exe, root, env):
    entered = 'echo("RENDER_SHOW_ENTERED"); while (true) {}'
    script = root / "interrupt.js"
    destination = root / "project.mkv"
    previous = b"previous delivery bytes"
    prefix = [exe, "edit"]
    for phase in ("startup", "callback"):
        script.write_text(entered if phase == "startup" else f"on_show_frame(() => {{ {entered} }});",
                          encoding="utf-8")
        saved = project(root, "interrupt", script, "nearest")
        destination.write_bytes(previous)
        command = [*prefix, "render", saved, "--allow-scripts", "--json",
                   "--preset", "reference", "-o", destination]
        interrupt_cli(command, root, env, phase, 2, ".project.mkv.freej-*")
        assert destination.read_bytes() == previous, phase
        print(f"PASS SIGINT cancelled project show {phase}, cleaned its partial output and preserved delivery")
    preview = root / "preview"
    interrupt_cli([*prefix, "preview", saved, "--allow-scripts", "--around-end", "clip",
                   "--json", "-o", preview], root, env, "cut-preview", 2, ".preview.freej-preview-*")
    assert not preview.exists()
    print("PASS SIGINT cancelled cut preview and removed its staging directory")
    interrupt_cli([*prefix, "play", saved, "--allow-scripts"], root, env, "screen-playback", 130)
    print("PASS SIGINT cancelled the active playback callback with status 130")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("driver", type=Path)
    parser.add_argument("--portable", action="store_true")
    parser.add_argument("--render-cli", action="store_true")
    args = parser.parse_args()
    driver = args.driver.resolve()
    env = dict(os.environ, SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy",
               SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    with tempfile.TemporaryDirectory(prefix="freej-show-ticks-", dir=Path.cwd()) as temp:
        root = Path(temp)
        if args.render_cli:
            render_cancellation(driver, root, env)
            return
        first = fixture(root, "first", "0x102010ff")
        reload = fixture(root, "reload", "0x408020ff")
        ended = fixture(root, "ended", "0x102010ff", stop=True)
        original = first.read_bytes()
        output = subprocess.run([driver, "--show-ticks", first, reload, ended], cwd=root, env=env,
                                text=True, capture_output=True, timeout=15)
        assert output.returncode == 0 and "SHOW_TICKS_PASS" in output.stdout, output
        calls = [line for line in output.stderr.splitlines() if line.startswith("TICK ")]
        assert calls == ["TICK first 0", "TICK first 1", "TICK first 2", "TICK first 0",
                         "TICK first 0", "TICK first 1", "TICK first 1", "TICK reload 0",
                         "TICK ended 0", "TICK ended 1"], calls
        print("PASS independent realms, forward/backward seek, cached tick, reload and quit", calls)
        cancellation(driver, root, env)
        if not args.portable:
            first.write_bytes(original)
            nearest = project(root, "nearest", first, "nearest")
            lanczos = project(root, "lanczos", first, "lanczos")
            output = subprocess.run([driver, "--show-ticks-copies", nearest, lanczos], cwd=root, env=env,
                                    text=True, capture_output=True, timeout=10)
            assert output.returncode == 0 and "SHOW_COPIES 2 0 2 1536" in output.stdout, output
            print(output.stdout.strip())


if __name__ == "__main__":
    main()
