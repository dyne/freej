# SPDX-License-Identifier: GPL-3.0-or-later
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile


def check(exe, scratch, windows):
    shutil.copyfile(Path(__file__).with_suffix(".js"), scratch / "show.js")
    # 1x1 24-bit BMP with one padded BGR row.
    (scratch / "tiny.bmp").write_bytes(
        struct.pack("<2sIHHI", b"BM", 58, 0, 0, 54)
        + struct.pack("<IiiHHIIiiII", 40, 1, 1, 1, 24, 0, 4, 0, 0, 0, 0)
        + b"\x00\x00\xff\x00"
    )
    env = dict(os.environ, HOME=str(scratch), SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy",
               SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    result = subprocess.run([exe, "edit", "render", "--show", "show.js", "--size", "16", "16",
                             "--fps", "25", "--duration", "4/25", "--preset", "reference",
                             "-o", "ordering.mkv"], cwd=scratch, env=env,
                            capture_output=True, text=True, timeout=15)
    assert result.returncode == 0, (exe, result.stdout, result.stderr)
    lines = result.stdout.splitlines() + result.stderr.splitlines()
    records = [line.removeprefix("OBJECTS ") for line in lines if line.startswith("OBJECTS ")]
    assert len(records) == 1, (exe, lines)
    actual = json.loads(records[0])

    frames = subprocess.check_output(
        [os.environ.get("FREEJ_WORKLOAD_FFMPEG", "ffmpeg"), "-v", "error", "-i", "ordering.mkv",
         "-fps_mode", "passthrough", "-threads", "1", "-pix_fmt", "rgba", "-f", "rawvideo", "-"],
        cwd=scratch, timeout=10)
    red = bytes.fromhex("ff0000ff")
    blue = bytes.fromhex("0000ffff")
    blend = bytes.fromhex("7f0080ff")

    def frame(box, accent):
        x0, y0, x1, y1 = box
        return b"".join(accent if x0 <= x < x1 and y0 <= y < y1 else red
                        for y in range(16) for x in range(16))

    assert frames == (frame((4, 4, 12, 12), blend) + red * 256
                      + frame((0, 0, 8, 8), blue) + red * 256), (
        exe, len(frames), [frames[i:i + 4].hex() for i in (0, 272, 1024, 2048, 3072)])

    position = "in function 'operator()': 'set_position requires two pixel coordinates'"
    invalid_filter = ("expected a live Filter" if windows else
                      "in function 'layer_add_filter': 'argument is not a Filter'")
    expected = {
        "dimension": [8, 8],
        "image": [1, 1],
        "imageReceiver": ("in function 'operator()': 'analyze requires an ImageLayer'" if windows
                          else "Method requires an instance of ImageLayer"),
        "imageOptions": "mode must be light, dark, color, alpha or edges",
        "staleLayer": "expected a live layer" if windows else "Method requires an instance of Layer",
        "staleFilter": "expected a live Filter" if windows else "Method requires an instance of Filter",
        "missingFilter": "add_filter requires a Filter" if windows else "layer_add_filter requires at least 1 arguments",
        "invalidFilter": invalid_filter,
        "invalidFilterId": "unknown filter registration: binding-test-missing" if windows else invalid_filter,
        "filterArgs": "set_parameter requires name/index and values",
        "parameterMissing": "filter parameter not found" if windows else "undefined",
        "setParameterArity": 2 if windows else 4,
        "positionMissing": position if windows else "in function 'layer_set_position': 'missing argument'",
        "positionBoolean": position if windows else "undefined",
        "positionExtra": position if windows else "undefined",
        "badPlacement": "layout box is outside supported pixel bounds",
        "badFit": "fit must be contain, cover or stretch",
        "badOpacity": "opacity must be between 0 and 1",
        "unboundPlacement": ("attach the layer before placing it" if windows else
                             "in function 'layer_place': 'attach the layer to a screen before placing it'"),
        "throwingGetter": "opacity getter",
    }
    assert actual == expected, (exe, {name: (actual.get(name), value) for name, value in expected.items()
                                       if actual.get(name) != value}, actual.keys() - expected.keys())
    return dict(pixels_sha256=hashlib.sha256(frames).hexdigest(), errors=actual)


with tempfile.TemporaryDirectory() as temp:
    for flavor, exe in zip(("linux", "windows"), sys.argv[1:], strict=True):
        work = Path(temp) / flavor
        work.mkdir()
        print(flavor, json.dumps(check(str(Path(exe).resolve()), work, flavor == "windows"), sort_keys=True))
