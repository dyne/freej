#!/usr/bin/env python3
"""Generate tiny fixtures and capture the unchanged production Linux Blitter."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import zlib


def write_png(path):
    # Top-left green, transparent magenta, half-alpha blue;
    # bottom-left quarter-alpha yellow, opaque cyan, opaque white.
    pixels = bytes.fromhex("00ff00ff ff00ff00 0000ff80 ffff0040 00ffffff ffffffff")

    def chunk(kind, data):
        return (struct.pack(">I", len(data)) + kind + data
                + struct.pack(">I", zlib.crc32(kind + data)))

    rows = b"\0" + pixels[:12] + b"\0" + pixels[12:]
    path.write_bytes(b"\x89PNG\r\n\x1a\n"
                     + chunk(b"IHDR", struct.pack(">IIBBBBB", 3, 2, 8, 6, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(rows, 9)) + chunk(b"IEND", b""))


def capture(driver, directory):
    directory.mkdir(parents=True, exist_ok=True)
    png = directory / "overlay.png"
    write_png(png)
    runs = []
    for number in (1, 2):
        output = directory / f"capture-{number}.txt"
        subprocess.run([str(driver), str(png), str(output)], check=True)
        runs.append(output.read_bytes())
    if runs[0] != runs[1]:
        raise AssertionError("original renderer changed between independent executions")
    scenes = dict(line.split() for line in runs[0].decode("ascii").splitlines())
    expected_names = {f"{op}-{opacity}" for op in ("SDL", "RGB", "NEG", "SRCALPHA")
                      for opacity in (0, 128, 255)}
    expected_names.update(("contain", "cover", "stretch", "clip", "outside", "ordered", "reversed"))
    if set(scenes) != expected_names or any(len(bytes.fromhex(p)) != 6 * 4 * 4 for p in scenes.values()):
        raise AssertionError("missing scene or malformed visible RGBA capture")
    if scenes["ordered"] == scenes["reversed"]:
        raise AssertionError("swapped order was not detected")
    golden = Path(__file__).with_name("linux-reference.json")
    original = json.loads(golden.read_text())
    if scenes != original:
        raise AssertionError("visible pixels differ from the frozen original Linux renderer")
    triple = bytes.fromhex(original["SRCALPHA-255"])
    triple = bytearray(triple)
    for y in range(4):
        for x in (4, 5):
            triple[(y * 6 + x) * 4:(y * 6 + x + 1) * 4] = bytes.fromhex("0000ffff")
    ordered = [(directory / f"capture-{n}.txt.ordered").read_text().split()[1] for n in (1, 2)]
    if ordered[0] != triple.hex() or ordered[1] != triple.hex():
        raise AssertionError("ordered base/movie/PNG differs from original PNG pixels plus opaque blue slot")
    manifest = {"format": "visible RGBA8, row-major, 6x4", "scenes": scenes,
                "sha256": hashlib.sha256(runs[0]).hexdigest(),
                "png_sha256": hashlib.sha256(png.read_bytes()).hexdigest(),
                "golden": "verified", "ordered_three": ordered[0]}
    (directory / "capture.json").write_bytes((json.dumps(manifest, sort_keys=True, separators=(",", ":")) + "\n").encode("ascii"))
    print(f"{driver.stem}: 19 original scenes match exactly (1824 RGBA bytes); ordered base/movie/PNG match (96 bytes); endpoint, padding and reversal checks passed")


if __name__ == "__main__":
    capture(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
