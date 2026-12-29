"""Run the liquid emblem replay using the production script host."""
from hashlib import sha256
import os
from pathlib import Path
import subprocess
import sys
import tempfile

here = Path(__file__).resolve().parent
live = (here / "liquid-emblem-live.js").read_bytes()
assert sha256(live).hexdigest() == "601c31282f3b985ed75792b3fdbfee643e54c1dd8c330b68b8730f4ee59924cd"
script = "\n".join(("const LIQUID_EMBLEM_REPLAY = true;",
                    live.decode(),
                    (here / "liquid-emblem-replay.js").read_text()))

# Pinned native production Picture samples, 160x120 straight RGBA8. Each
# entry is (paint time, attached invert filters, SHA-256 of visible bytes).
first = "96a0ce187ccf5e888fdf66aa164e618cb1514258c301334c075db2e6eb3d75bc"
second = "b053d75143a7d1d71c5a40ab1757da7e1b37b6ae3d2acc1ed2259fafe1a75ea7"
expected = [
    ("1.7", "0", first),
    ("1.7", "1", "9df433eb5280a1f89c8fac8ff910af3ab17256cafc3d40d20aa9c68f7b976333"),
    ("1.7", "2", first),
    ("4.5", "2", second),
    ("4.5", "1", "4ad2ae5af927d5007aee725225326d9d8da902c8aeb0b4046061706142545788"),
    ("4.5", "0", second),
    ("7.5", "0", "dcedcab575873ca182fc31418d02370ce7ce55b857fb525b41155360cb8f1289"),
    ("10.7", "0", first),
]
host = Path(sys.argv[1]).resolve()
summary = "PASS liquid emblem morph, loop and filter attachment/removal"
for repeat in range(2):
    with tempfile.TemporaryDirectory(prefix="freej-emblem-") as directory:
        root = Path(directory)
        source = root / "liquid-emblem.js"
        source.write_text(script)
        env = dict(os.environ, HOME=directory, SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
        test = subprocess.run([host, "sample-frame", source, root / "screen.bgra"],
                              cwd=root, env=env, capture_output=True, text=True, timeout=15)
        lines = test.stdout.splitlines()
        diagnostics = [line for line in lines if not line.startswith("RGBA ")][-8:]
        assert test.returncode == 0 and summary in lines, (diagnostics, test.stderr[-4000:])
        captures = []
        for line in lines:
            if line.startswith("RGBA "):
                _, seconds, passes, encoded = line.split()
                rgba = bytes.fromhex(encoded)
                assert len(rgba) == 160 * 120 * 4, (seconds, passes, len(rgba))
                captures.append((seconds, passes, sha256(rgba).hexdigest()))
        assert captures == expected, (repeat, captures, expected)
print(summary + " and 8 frozen Picture frames on each of 2 runs")
