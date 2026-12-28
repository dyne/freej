"""Run the same pixel, vector and script checks through both native hosts."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib


def chunk(kind, payload):
    return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind + payload))


# Synthetic 64x48 RGBA screenshot. A frame with a hole, a solid button,
# and isolated pixels touching diagonally at the bottom right.
def pixel(x, y):
    border = 4 <= x < 30 and 6 <= y < 26 and not (8 <= x < 26 and 10 <= y < 22)
    if border or (40 <= x < 56 and 9 <= y < 25) or (x, y) in ((62, 46), (63, 47)):
        return bytes((255, 202, 97, 255))
    return bytes((10, 20, 32, 255))


with tempfile.TemporaryDirectory() as root:
    work = Path(root)
    rows = b"".join(b"\0" + b"".join(pixel(x, y) for x in range(64)) for y in range(48))
    header = struct.pack(">IIBBBBB", 64, 48, 8, 6, 0, 0, 0)
    (work / "screenshot.png").write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
                                          chunk(b"IDAT", zlib.compress(rows)) + chunk(b"IEND", b""))
    script = Path(__file__).with_suffix(".js").resolve()
    skill = script.parents[1] / ".agents/skills/freej"
    orbit = skill / "scripts/image-orbit.js"
    guide = (skill / "references/image-analysis.md").read_text(encoding="utf-8")
    highlight = work / "highlight.js"
    highlight.write_text(guide.split("```javascript\n", 1)[1].split("```", 1)[0], encoding="utf-8")
    for show, frames in [(script, "0,1"), (highlight, "0"), (orbit, "0,30,60,119")]:
        result = subprocess.run([sys.argv[1], "edit", "preview", "--show", str(show),
                                 "--size", "64", "48", "--fps", "24", "--frames", frames,
                                 "-o", show.stem + ".png"], cwd=work, capture_output=True, timeout=30,
                                env=dict(os.environ, SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy"))
        assert result.returncode == 0, (result.returncode, result.stdout, result.stderr)
        if show == highlight:
            assert b'REGION {"x":40,"y":9,"width":16,"height":16,"area":256}' in result.stdout + result.stderr
        assert (work / (show.stem + ".png")).read_bytes().startswith(b"\x89PNG")
