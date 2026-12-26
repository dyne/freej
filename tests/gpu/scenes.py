"""Frozen live show and separate editor CPU references; no golden update mode."""
import copy
import hashlib
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

sys.dont_write_bytecode = True


def digest(data):
    return hashlib.sha256(data).hexdigest()


def run(command, log):
    # Separate FILE streams can flush a partial stdout line before a stderr
    # notice (notably on musl). Keep the exact script trace and all diagnostics.
    errors = log.with_suffix(".stderr.log")
    with log.open("wb") as stream, errors.open("wb") as diagnostics:
        result = subprocess.run(list(map(str, command)), stdout=stream, stderr=diagnostics, timeout=30)
    if result.returncode:
        raise AssertionError(f"command exit={result.returncode}: {command}; diagnostic={log}, {errors}")


def live(driver, clock, root, control):
    output = root / f"live-{control}.json"
    log = root / f"live-{control}.log"
    mode = control if control in ("order", "clear", "focus") else "normal"
    run([driver, output, clock, mode], log)
    trace = [json.loads(line[len("GPU_CLOCK "):]) for line in log.read_text().splitlines()
             if line.startswith("GPU_CLOCK ")]
    expected_clock = [dict(frame=n, calls=n+1, num=n, den=25) for n in range(8)] * 4
    assert trace == expected_clock, "observed script callback cardinality/clock mismatch"
    scenes = json.loads(output.read_text())
    assert [s["name"] for s in scenes] == ["one-movie", "two-videos-logo-caption",
                                          "eight-translucent-tiles", "no-clear-feedback"]
    for scene in scenes:
        assert len(scene["frames"]) == 8
        for n, frame in enumerate(scene["frames"]):
            # Values observed in the script trace, including the final callback.
            frame["script_calls"] = trace.pop(0)["calls"]
            assert (frame["tick"], frame["clock_num"], frame["clock_den"],
                    frame["script_dispatches"], frame["output_generation"]) == (n, n, 25, n + 1, n + 1)
            assert len(bytes.fromhex(frame["pixels"])) == scene["width"] * scene["height"] * 4
    held = scenes[0]["frames"][2:5]
    assert held[0]["source_generations"] == held[1]["source_generations"] == held[2]["source_generations"]
    assert len({f["pixels"] for f in held}) == 3, "angle-only changes must alter visible pixels"
    return scenes


def compact(scenes):
    result = copy.deepcopy(scenes)
    for scene in result:
        for source in scene["inputs"]:
            source["sha256"] = digest(bytes.fromhex(source.pop("pixels")))
        for frame in scene["frames"]:
            frame["sha256"] = digest(bytes.fromhex(frame.pop("pixels")))
    return result


def mismatch(before, after, required_scene):
    for scene, candidate in zip(before, after):
        if scene["name"] != required_scene:
            continue
        for frame, changed in zip(scene["frames"], candidate["frames"]):
            a, b = bytes.fromhex(frame["pixels"]), bytes.fromhex(changed["pixels"])
            for offset, (expected, actual) in enumerate(zip(a, b)):
                if expected != actual:
                    pixel, channel = divmod(offset, 4)
                    y, x = divmod(pixel, scene["width"])
                    return dict(scene=required_scene, frame=frame["tick"], x=x, y=y,
                                channel="BGRA"[channel], expected=expected, actual=actual,
                                row_stride=scene["row_stride"], byte_offset=y * scene["row_stride"] + x * 4 + channel)
    raise AssertionError(f"negative control changed no visible bytes in {required_scene}")


def rgb(source, tick, width=17, height=11):
    return b"".join(bytes(((source * 101 + x * 19 + y * 11 + tick * 29) & 255,
                           (source * 23 + x * 7 + y * 71 + tick * 3) & 255,
                           (source * 59 + x * 37 + y * 13 + tick * 17) & 255))
                    for y in range(height) for x in range(width))


def bmp_rgb(path):
    data = path.read_bytes()
    assert data[:2] == b"BM"
    offset, = struct.unpack_from("<I", data, 10)
    width, height = struct.unpack_from("<ii", data, 18)
    bits, = struct.unpack_from("<H", data, 28)
    assert (width, height, bits) == (17, 11, 24)
    stride = (width * 3 + 3) & ~3
    return b"".join(data[offset + y * stride + x * 3:offset + y * stride + x * 3 + 3][::-1]
                    for y in reversed(range(height)) for x in range(width))


def editor(cli, root):
    root.mkdir()
    ffmpeg = shutil.which("ffmpeg")
    assert ffmpeg, "independent fixture encoder is required"
    inputs, provenance = [], []
    for source in range(2):
        raw = root / f"source-{source}.rgb"
        data = b"".join(rgb(source, tick) for tick in range(8))
        raw.write_bytes(data)
        movie = root / f"source-{source}.mov"
        run([ffmpeg, "-v", "error", "-f", "rawvideo", "-pixel_format", "rgb24",
             "-video_size", "17x11", "-framerate", "25", "-i", raw,
             "-c:v", "rawvideo", "-threads", "1", "-fflags", "+bitexact", movie], root / f"fixture-{source}.log")
        inputs.append(dict(source=source, raw_sha256=digest(data)))
        provenance.append(dict(file=movie.name, sha256=digest(movie.read_bytes())))
    (root / "media-provenance.json").write_text(json.dumps(provenance, indent=2) + "\n")
    q = lambda n, d=1: dict(num=n, den=d)
    result = []
    for count in (1, 2):
        doc = dict(format="freej-edit", version=2, id="gpu-cpu-reference", revision=1,
                   assets=[dict(id=f"a{i}", path=f"source-{i}.mov") for i in range(count)],
                   tracks=[dict(id=f"v{i}", kind="video") for i in range(count)],
                   clips=[dict(id=f"c{i}", asset=f"a{i}", track=f"v{i}", stream=0, at=q(0),
                               range=dict(unit="frames", start=0, end=8),
                               fade_in=q(8, 25) if i else q(0), fade_out=q(0),
                               transform=dict(fit="fit", rotation=0, crop=None)) for i in range(count)],
                   canvas=dict(width=17, height=11), cadence=q(25), audio=dict(sample_rate=48000, channels=2))
        project = root / f"project-{count}.json"
        project.write_text(json.dumps(doc, sort_keys=True) + "\n")
        frames = []
        for tick in (0, 3, 7):
            output = root / f"swatch-{count}-{tick}"
            run([cli, "edit", "swatch", project, "--frame", tick, "-o", output, "--json"],
                root / f"swatch-{count}-{tick}.log")
            answer = json.loads((output / "swatch.json").read_text())
            assert answer["ok"] and answer["frame"] == tick
            assert answer["time"]["num"] * 25 == tick * answer["time"]["den"]
            actual = bmp_rgb(output / "after.bmp")
            assert actual == bmp_rgb(output / "before.bmp")
            if count == 1:
                assert actual == rgb(0, tick), f"editor single-movie scalar RGB oracle tick {tick}"
            frames.append(dict(tick=tick, clock_num=tick, clock_den=25, sha256=digest(actual)))
        result.append(dict(name=f"editor-{count}-movies", project_sha256=digest(project.read_bytes()),
                           inputs=inputs[:count], frames=frames))
    return result


def main():
    driver, golden, scratch, cli, clock = map(Path, sys.argv[1:])
    scratch.mkdir(parents=True, exist_ok=True)
    scratch_base = scratch
    scratch = Path(tempfile.mkdtemp(prefix="run-", dir=scratch))
    expected = json.loads(golden.read_text())
    assert expected["schema"] == 1 and expected["clock_sha256"] == digest(clock.read_bytes())
    before = live(driver, clock, scratch, "normal")
    again = live(driver, clock, scratch, "again")
    assert before == again, "same frozen inputs changed live reference pixels"
    assert compact(before) == expected["live"], "live scene/input/history differs from frozen manifest"
    controls = []
    for control, name in (("order", "two-videos-logo-caption"), ("clear", "no-clear-feedback")):
        changed = live(driver, clock, scratch, control)
        controls.append(dict(control=control, mismatch=mismatch(before, changed, name)))
    focus = live(driver, clock, scratch, "focus")
    assert [[f["pixels"] for f in s["frames"]] for s in focus] == [[f["pixels"] for f in s["frames"]] for s in before]
    for label, script in (("suppressed", "// no callback registered\n"),
                          ("last-suppressed", clock.read_text().replace("    const time = show_time();",
                           "    const time = show_time(); if (time.frame === 7) return;"))):
        broken = scratch / f"{label}.js"
        broken.write_text(script)
        try:
            live(driver, broken, scratch, label)
        except AssertionError as error:
            assert str(error) == "observed script callback cardinality/clock mismatch", error
            controls.append(dict(control=label, detected=str(error)))
        else:
            raise AssertionError(f"{label} callback escaped detection")
    malformed = scratch / "malformed-clock.js"
    malformed.write_text(clock.read_text().replace("time.den !== 25", "time.den !== 24"))
    invalid_log = scratch / "malformed-clock.log"
    try:
        run([driver, scratch / "malformed-clock.json", malformed, "normal"], invalid_log)
    except AssertionError:
        assert "replay script clock or invocation count changed" in invalid_log.with_suffix(".stderr.log").read_text()
        controls.append(dict(control="malformed-clock", detected="script clock assertion rejected invalid denominator"))
    else:
        raise AssertionError("malformed script clock escaped detection")
    editing = editor(cli, scratch / "editor-first")
    assert editing == editor(cli, scratch / "editor-again"), "same inputs changed editor reference pixels"
    assert editing == expected["editor"], "editor differs from frozen input/output manifest"
    summary = dict(live_frames=32, live_runs=8, live_completed_runs=7, live_validated_runs=5,
                   callback_negative_runs=3, editor_frames=6, editor_runs=2,
                   mixer_compared_frames=30, controls=controls, focus_pixels_unchanged=True,
                   golden_sha256=digest(golden.read_bytes()), live_capture_sha256=digest((scratch / "live-normal.json").read_bytes()))
    (scratch / "result.json").write_text(json.dumps(summary, indent=2) + "\n")
    (scratch_base / "latest.json").write_text(json.dumps(dict(evidence=str(scratch), **summary), indent=2) + "\n")
    print(json.dumps(summary, sort_keys=True))


if __name__ == "__main__":
    main()
