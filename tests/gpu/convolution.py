#!/usr/bin/env python3
"""Independent integer convolution oracle and native driver observations."""
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


KERNELS = (
    ((0, 0, 0, 0, 256, 0, 0, 0, 0), 0),
    ((0, -256, 0, -256, 1280, -256, 0, -256, 0), 0),
    ((-256, -256, -256, -256, 2048, -256, -256, -256, -256), 0),
    ((-105, 261, 0, 142, -185, 0, 73, 99, -13), -1093),
    ((0, 0, 0, 0, 128, 0, 0, 0, 0), 128),
    ((0, 0, 0, 0, -256, 0, 0, 0, 0), -128),
    ((32767, 0, 0, 0, 0, 0, 0, 0, 0), 2139127934),
    ((-32768, 0, 0, 0, 0, 0, 0, 0, 0), -2139127679),
)


def oracle(pixels, width, height, weights, bias, control=None):
    def read(x, y):
        x = max(0, min(width - 1, x))
        y = max(0, min(height - 1, y))
        return pixels[y * width + x]

    raw = bytearray()
    if control == "flip":
        weights = weights[::-1]
    for y in range(height):
        for x in range(width):
            neighbors = [read(i, j) for j in range(y - 1, y + 2) for i in range(x - 1, x + 2)]
            for c in range(3):
                accum = bias + sum(weight * sample[c] for weight, sample in zip(weights, neighbors))
                quantized = (accum + (0 if control == "truncate" else 128)) // 256
                raw.append(max(0, min(255, quantized)))
            alpha = read(x, y)[3]
            raw.append(255 if control == "opaque" else alpha)
    return bytes(raw)


def input_pixels(width, height, fixture):
    for y in range(height):
        for x in range(width):
            if fixture == 0:
                yield 17, 34, 51, 128
            elif fixture == 2:
                if x == 0 or y == 0:
                    yield 240, 15, 129, 127
                elif x == width - 1 or y == height - 1:
                    yield 25, 87, 219, 255
                else:
                    yield 47, 95, 143, 0
            elif fixture == 3:
                yield (x * 71 + y * 13) % 256, (x * 17 + y * 97) % 256, (x * 43 + y * 19) % 256, 255 if (x + y) % 3 else 0
            else:
                raise ValueError(fixture)


def main(scalar, parent, gpu=None):
    parent = Path(parent).resolve()
    parent.mkdir(parents=True, exist_ok=True)
    folder = Path(tempfile.mkdtemp(prefix="convolution-", dir=parent))
    env = dict(os.environ, SDL_VIDEODRIVER="offscreen", SDL_AUDIODRIVER="dummy", MESA_SHADER_CACHE_DISABLE="true")
    if icd := env.get("FREEJ_GPU_TEST_ICD"):
        assert Path(icd).is_file()
        env.update(VK_DRIVER_FILES=icd, VK_ICD_FILENAMES=icd)

    def run(driver, label, scenario="convolution"):
        capture = folder / label
        command = [str(Path(driver).resolve()), str(capture), scenario]
        start = datetime.now(timezone.utc).isoformat()
        result = subprocess.run(command, env=env, capture_output=True, timeout=60)
        capture.mkdir(exist_ok=True)
        log = result.stdout + result.stderr
        (capture / "driver.log").write_bytes(log)
        (capture / "run.json").write_text(json.dumps({
            "command": command, "cwd": os.getcwd(), "exit": result.returncode, "observedAt": start,
            "completedAt": datetime.now(timezone.utc).isoformat(), "logSHA256": hashlib.sha256(log).hexdigest(),
        }, indent=2) + "\n")
        if result.returncode == 77 and not icd:
            sys.exit(77)
        assert result.returncode == 0, (label, capture)
        receipt = json.loads((capture / "results.json").read_bytes())
        assert receipt["rejected"] == ["positive accumulator", "negative accumulator", "weight narrowing", "bias magnitude"]
        return receipt, (capture / "frames.rgba").read_bytes()

    scalar_receipt, cpu = run(scalar, "scalar")
    assert scalar_receipt["mode"] == "cpu-only"
    cases = scalar_receipt["cases"]
    expected_cases = [(w, h, f, k) for w, h in ((1, 1), (1, 9), (9, 1), (17, 9), (31, 7), (16, 16))
                      for f in (0, 2, 3) for k in range(len(KERNELS))]
    assert [(c["width"], c["height"], c["fixture"], c["kernel"]) for c in cases] == expected_cases
    expected = bytearray()
    flipped = bytearray()
    mismatches = dict(flip=0, truncate=0, opaque=0)
    for case in cases:
        width, height, fixture, k = (case[key] for key in ("width", "height", "fixture", "kernel"))
        raw = list(input_pixels(width, height, fixture))
        normal = oracle(raw, width, height, *KERNELS[k])
        assert case["offset"] == len(expected) and case["bytes"] == len(normal)
        expected.extend(normal)
        for control in mismatches:
            altered = oracle(raw, width, height, *KERNELS[k], control=control)
            mismatches[control] += sum(a != b for a, b in zip(normal, altered))
            if control == "flip":
                flipped.extend(altered)
    assert cpu == expected
    assert all(mismatches.values()), mismatches
    mode = "cpu-only"
    if gpu:
        receipt, device = run(gpu, "gpu")
        mode = receipt["mode"]
        assert mode in ("vulkan", "gpu-effects-disabled") and receipt["cases"] == cases and device == expected
        mutation, device = run(gpu, "gpu-reversed", "convolution-reversed")
        assert mutation == receipt and device == flipped and device != expected
    (folder / "verified.json").write_text(json.dumps({
        "mode": mode, "cases": len(cases), "controls": mismatches, "sha256": hashlib.sha256(expected).hexdigest(),
    }, indent=2) + "\n")
    print(f"PASS convolution: {len(cases)} exact vectors, 4 rejected kernels, 3 discriminating controls, {mode}; {folder}")


if __name__ == "__main__":
    main(*sys.argv[1:])
