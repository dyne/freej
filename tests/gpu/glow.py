#!/usr/bin/env python3
"""Pass-by-pass integer oracle for glow and native GPU capture checks."""
import datetime
import hashlib
import json
import math
import os
from pathlib import Path
import subprocess
import sys
import tempfile


CONTROLS = [
    (1, 192, 48, 255, 0xffb05b), (8, 192, 48, 255, 0xffb05b),
    (4, 192, 48, 255, 0xffb05b), (8, 192, 0, 255, 0xffb05b),
    (4, 192, 48, 173, 0x49d7ff), (0, 192, 48, 255, 0xffb05b),
    (4, 192, 48, 0, 0xffb05b), (4, 192, 48, 255, 0xffb05b),
]
FIXTURES = (0, 0, 1, 1, 2, 2, 2, 3)


def over(behind, in_front):
    a = in_front[3]
    if not a:
        return behind
    front_mass, back_mass = a * 255, behind[3] * (255 - a)
    den = front_mass + back_mass
    return tuple((f * front_mass + b * back_mass + den // 2) // den for b, f in zip(behind[:3], in_front[:3])) + (
        (den + 127) // 255,)


def fixture_pixels(width, height, fixture):
    out = []
    for y in range(height):
        for x in range(width):
            rgba = (0, 0, 0, 0)
            if fixture == 0 and x == width // 2 and y == height // 2:
                rgba = (255, 255, 255, 255)
            if fixture == 1 and x < 2:
                rgba = (176, 128, 64, 255)
            if fixture == 2:
                if 1 <= x < 5 and 1 <= y < 5:
                    rgba = (255, 255, 255, 128)
                if 3 <= x < 7 and 3 <= y < 7:
                    rgba = over(rgba, (0, 255, 255, 128))
            if fixture == 3:
                rgba = (255, 154, 255, 0)
            out.append(rgba)
    return out


def oracle(pixels, width, height, controls, control=None):
    radius, threshold, spread, gain, color = controls
    tint = (color >> 16, (color >> 8) & 255, color & 255)
    mask = []
    for *rgb, alpha in pixels:
        level = max(rgb)
        if control == "hidden":
            alpha = 255
        if level >= threshold:
            mask.append(alpha)
        elif spread:
            mask.append((alpha * max(0, level + spread - threshold) + spread // 2) // spread)
        else:
            mask.append(0)
    sigma = max(radius / 2, 0.5)
    samples = [math.exp(-(distance ** 2) / (2 * sigma ** 2)) for distance in range(-radius, radius + 1)]
    weights = [math.floor(sample * 16384 / sum(samples) + .5) for sample in samples]
    weights[radius] += 16384 - sum(weights)
    for horizontal in (True, False):
        plane = []
        for y in range(height):
            for x in range(width):
                accum = 0
                for d, weight in enumerate(weights, -radius):
                    sx, sy = (x + d, y) if horizontal else (x, y + d)
                    if control == "edge" and not (0 <= sx < width and 0 <= sy < height):
                        continue
                    sx, sy = min(width - 1, max(sx, 0)), min(height - 1, max(sy, 0))
                    accum += mask[sy * width + sx] * weight
                plane.append((accum + 8192) // 16384)
        mask = plane
    entries = []
    for source, value in zip(pixels, mask):
        alpha = (value * gain + 127) // 255
        colored = tint + (alpha,)
        if control == "foreground":
            entries.append(over(source, colored))
        else:
            entries.append(over(colored, source) if alpha else source)
    return bytes(channel for pixel in entries for channel in pixel)


def main(scalar, parent, gpu=None):
    parent = Path(parent).resolve()
    parent.mkdir(parents=True, exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix="glow-", dir=parent))
    env = dict(os.environ, SDL_VIDEODRIVER="offscreen", SDL_AUDIODRIVER="dummy", MESA_SHADER_CACHE_DISABLE="true")
    if icd := env.get("FREEJ_GPU_TEST_ICD"):
        assert Path(icd).is_file()
        env.update(VK_DRIVER_FILES=icd, VK_ICD_FILENAMES=icd)

    def run(driver, mode):
        path = out / mode
        path.mkdir()
        command = [str(Path(driver).resolve()), str(path), "glow"]
        start = datetime.datetime.now(datetime.timezone.utc).isoformat()
        result = subprocess.run(command, env=env, capture_output=True, timeout=60)
        log = result.stdout + result.stderr
        (path / "driver.log").write_bytes(log)
        (path / "run.json").write_text(json.dumps({
            "command": command, "cwd": os.getcwd(), "exit": result.returncode, "observedAt": start,
            "completedAt": datetime.datetime.now(datetime.timezone.utc).isoformat(), "logSHA256": hashlib.sha256(log).hexdigest(),
        }, indent=2) + "\n")
        if result.returncode == 77 and not icd:
            sys.exit(77)
        assert result.returncode == 0, (mode, path)
        return json.loads((path / "results.json").read_bytes()), (path / "frames.rgba").read_bytes()

    capture, cpu = run(scalar, "scalar")
    cases = capture["cases"]
    expected_cases = [(w, h, fixture, i) for w, h in ((16, 16), (17, 9), (1, 9), (9, 1))
                      for i, fixture in enumerate(FIXTURES)]
    assert [(c["width"], c["height"], c["fixture"], c["case"]) for c in cases] == expected_cases
    assert capture["mode"] == "cpu-only" and capture["rejected"] == ["spatial-glow"] * 3
    raw = bytearray()
    changes = {name: 0 for name in ("hidden", "edge", "foreground")}
    for case in cases:
        w, h, fixture, i = (case[key] for key in ("width", "height", "fixture", "case"))
        source = fixture_pixels(w, h, fixture)
        truth = oracle(source, w, h, CONTROLS[i])
        assert case["offset"] == len(raw) and case["bytes"] == len(truth)
        for control in changes:
            changes[control] += sum(a != b for a, b in zip(truth, oracle(source, w, h, CONTROLS[i], control)))
        raw.extend(truth)
    assert cpu == raw and all(changes.values())
    mode = capture["mode"]
    if gpu:
        device, bytes_ = run(gpu, "gpu")
        mode = device["mode"]
        assert mode in ("vulkan", "gpu-effects-disabled") and device["cases"] == cases and bytes_ == raw
        if mode == "vulkan":
            assert device["rejected"] == ["spatial-glow"] * 3 + ["byte-budget"]
            resident = device["residency"]
            assert resident["frames"] == 32 and resident["draws"] == 128 and resident["downloads"] == 0
            # Input texture and upload staging, plus the output and reusable scratch textures.
            assert resident["uploaded"] == 16 * 16 * 4 and resident["resident"] == 4 * 16 * 16 * 4
            assert resident["allocations"] == 4
        else:
            assert device["rejected"] == ["spatial-glow"] * 3
    (out / "verified.json").write_text(json.dumps({
        "mode": mode, "cases": len(cases), "controls": changes, "sha256": hashlib.sha256(raw).hexdigest(),
    }, indent=2) + "\n")
    print(f"PASS glow: {len(cases)} exact vectors, 3 negative controls, {mode}; {out}")


if __name__ == "__main__":
    main(*sys.argv[1:])
