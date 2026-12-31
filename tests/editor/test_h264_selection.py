# SPDX-License-Identifier: GPL-3.0-or-later
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


driver, freej = map(lambda arg: Path(arg).resolve(), sys.argv[1:])
subprocess.run([driver], check=True, timeout=10)

env = {**os.environ, "FREEJ_H264_ENCODER": "invalid", "SDL_VIDEODRIVER": "dummy",
       "SDL_AUDIODRIVER": "dummy"}
with tempfile.TemporaryDirectory(prefix="freej-h264-selection-", dir=Path.cwd()) as temp:
    root = Path(temp)
    script = root / "show.js"
    script.write_text("run(0.1);\n")
    destination = root / "existing.mkv"
    destination.write_bytes(b"previous output")
    project = Path(__file__).resolve().parents[2] / "doc/windows-sdk/live.yaml"
    cases = (["--show", script, "--size", "64", "48", "--fps", "25", "--duration", "0.12"],
             [project, "--allow-scripts"])
    for args in cases:
        for output in (destination, root / "new.mkv"):
            command = [freej, "edit", "render", *args, "--preset", "h264", "--json", "-o", output]
            result = subprocess.run(command, cwd=root, env=env, capture_output=True, timeout=10)
            assert result.returncode != 0, result.stdout
            assert b"invalid FREEJ_H264_ENCODER (invalid)" in result.stdout, (result.stdout, result.stderr)
            assert not json.loads(result.stdout)["ok"]
            assert b"FreeJ video encoder=" not in result.stderr, result.stderr
            assert set(root.iterdir()) == {script, destination}
            assert destination.read_bytes() == b"previous output"

    pending = root / "direct.mkv.freej-part"
    pending.mkdir()
    sentinel = pending / "sentinel"
    sentinel.write_bytes(b"pending output")
    subprocess.run([driver, root / "direct.mkv"], cwd=root, env=env, check=True, timeout=10)
    assert sentinel.read_bytes() == b"pending output"
    assert not (root / "direct.mkv").exists()
