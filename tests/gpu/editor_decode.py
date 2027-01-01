"""Use real raw-NV12 demux/seek with a controlled staged-frame decoder fixture."""
import copy
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

driver, cli, parent, modules = (Path(arg).resolve() for arg in sys.argv[1:])
parent.mkdir(parents=True, exist_ok=True)
root = Path(tempfile.mkdtemp(prefix="seek-", dir=parent))
env = dict(os.environ, SDL_VIDEODRIVER="offscreen", SDL_AUDIODRIVER="dummy",
           FREEJ_MOVIE_DECODE="vaapi", FREEJ_MOVIE_DEVICE="/freej-no-render-node",
           HOME=str(root / "home"), MESA_SHADER_CACHE_DISABLE="true")
if "FREEJ_GPU_TEST_ICD" in env:
    env["VK_DRIVER_FILES"] = env["VK_ICD_FILENAMES"] = env["FREEJ_GPU_TEST_ICD"]
plugins = Path(env["HOME"]) / ".freej/plugins"
plugins.mkdir(parents=True)
if (modules / "brightness.so").is_file():
    shutil.copyfile(modules / "brightness.so", plugins / "brightness.so")


def run(name, args, data=None, fixture=False):
    child_env = env.copy()
    if fixture:
        child_env.pop("LD_LIBRARY_PATH", None)
    argv = [str(arg) for arg in args]
    result = subprocess.run(argv, env=child_env, cwd=root, input=data, capture_output=True, timeout=60)
    (root / f"{name}.stdout").write_bytes(result.stdout)
    (root / f"{name}.stderr").write_bytes(result.stderr)
    (root / f"{name}.json").write_text(json.dumps({"command": argv, "exit": result.returncode}) + "\n")
    if result.returncode == 77 and name == "editor":
        print(f"SKIP software Vulkan unavailable; {root}")
        sys.exit(77)
    assert result.returncode == 0, (name, root, result.stderr[-400:])
    return result.stdout


def q(num, den=1):
    return {"num": num, "den": den}


assets = []
clips = []
for n, track in enumerate(("base", "overlay")):
    name = f"clip{n}.mkv"
    raw = bytearray()
    for frame in range(10):
        raw += bytes((38 + frame * 9 + x * 7 + y * 3 + n * 11) % 256 for y in range(13) for x in range(17))
        raw += bytes((90 + frame * 3 + x * 5 + y * 7 + n * 21) % 256 for y in range(7) for x in range(18))
    run(f"clip{n}", ["ffmpeg", "-v", "error", "-f", "rawvideo", "-pix_fmt", "nv12", "-s", "17x13",
                     "-r", "20", "-i", "pipe:0", "-c:v", "copy", "-vtag", "NV12", name], raw, fixture=True)
    assets.append({"id": f"asset{n}", "path": name})
    clips.append({"id": f"input{n}", "track": track, "asset": f"asset{n}", "stream": 0, "at": q(n, 20),
                  "range": {"unit": "frames", "start": 0, "end": 10},
                  "fade_in": q(0), "fade_out": q(0),
                  "transform": {"fit": "fit", "rotation": 0, "crop": None, "controls": {"opacity": {
                      "value": .5 if n else 1, "interpolation": "linear", "keys": []}}}})

project = {"format": "freej-edit", "version": 2, "id": "editor-decode", "revision": 1,
           "assets": assets, "tracks": [{"id": name, "kind": "video"} for name in ("base", "overlay")],
           "clips": clips, "canvas": {"width": 24, "height": 24}, "cadence": q(20),
           "audio": {"sample_rate": 48000, "channels": 2}}
catalog = json.loads(run("capabilities", [cli, "edit", "capabilities", "--json"]))
brightness = next(effect["id"] for effect in catalog["effects"] if effect["display_name"].lower() == "brightness")
filtered = copy.deepcopy(project)
filtered["clips"][1]["effects"] = [{"id": "inserted", "plugin": brightness, "bypass": False,
                                   "parameters": {"p1": {"value": .8, "interpolation": "linear", "keys": []}}}]
for name, data in (("timeline.json", project), ("filtered.json", filtered)):
    (root / name).write_text(json.dumps(data))
print(run("editor", [driver, "timeline.json", "filtered.json"]).decode().strip())
print(f"Evidence: {root}")
