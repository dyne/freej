"""Compare visible BGRA bytes to a frozen CPU oracle; never update the oracle."""
import hashlib
import json
from pathlib import Path
import subprocess
import sys


def compare(capture, expected):
    if expected.get("schema") != 1 or len(expected.get("frames", [])) != 8:
        raise AssertionError("expected exactly eight golden frames with schema 1")
    lines = capture.decode("ascii").splitlines()
    if lines[:3] != expected["header_and_inputs"]:
        raise AssertionError("fixture or row stride changed")
    if len(lines) != 11:
        raise AssertionError("expected exactly eight captured frames")
    for frame, (line, golden) in enumerate(zip(lines[3:], expected["frames"])):
        prefix = f"frame {frame} "
        if not line.startswith(prefix):
            raise AssertionError(f"missing frame {frame}")
        actual = bytes.fromhex(line[len(prefix):])
        wanted = bytes.fromhex(golden)
        if len(actual) != 9 * 7 * 4 or len(wanted) != len(actual):
            raise AssertionError(f"frame={frame}: invalid visible byte count")
        for offset, (a, b) in enumerate(zip(actual, wanted)):
            if a != b:
                pixel, channel = divmod(offset, 4)
                y, x = divmod(pixel, 9)
                raise AssertionError(f"frame={frame} x={x} y={y} channel={'BGRA'[channel]} "
                                     f"expected={b} actual={a} row_stride=48 byte_offset={y * 48 + x * 4 + channel}")


def main():
    driver, golden, scratch, mode = sys.argv[1:]
    directory = Path(scratch)
    directory.mkdir(parents=True, exist_ok=True)
    expected = json.loads(Path(golden).read_text())
    runs = []
    for n in range(2 if mode == "replay" else 1):
        output = directory / f"capture-{n}.txt"
        subprocess.run([driver, str(output)] + (["--mutate"] if mode == "mutation" else []), check=True)
        data = output.read_bytes()
        if mode == "mutation":
            try:
                compare(data, expected)
            except AssertionError as error:
                diagnostic = str(error)
                if not diagnostic.startswith("frame=3 x=2 y=1 channel=G "):
                    raise
                (directory / "mismatch.txt").write_text(diagnostic + "\n")
                print("detected one-channel mutation: " + diagnostic)
            else:
                raise AssertionError("one-channel mutation escaped detection")
        else:
            compare(data, expected)
            # Missing or extra golden frames must never be hidden by zip().
            for frames in (expected["frames"][:-1], expected["frames"] + expected["frames"][:1]):
                try:
                    compare(data, dict(expected, frames=frames))
                except AssertionError as error:
                    if str(error) != "expected exactly eight golden frames with schema 1":
                        raise
                else:
                    raise AssertionError("malformed golden frame count escaped detection")
        runs.append(data)
    if mode == "replay" and runs[0] != runs[1]:
        raise AssertionError("same frozen inputs changed reference pixels")
    summary = {"mode": mode, "runs": len(runs), "frames_per_run": 8,
               "capture_sha256": [hashlib.sha256(data).hexdigest() for data in runs],
               "golden_sha256": hashlib.sha256(Path(golden).read_bytes()).hexdigest()}
    (directory / "result.json").write_text(json.dumps(summary, indent=2) + "\n")
    print(json.dumps(summary, sort_keys=True))


if __name__ == "__main__":
    main()
