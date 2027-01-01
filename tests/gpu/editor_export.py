#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Exercise saved-edit file delivery through the production CPU and Vulkan routes."""
import copy
from collections import Counter
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import wave

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "editor"))
from test_show_ticks import fixture, interrupt_cli, project as script_project
from editor_overlay_fixture import overlays, titles

cli, parent = map(lambda value: Path(value).resolve(), sys.argv[1:3])
avcodec_major = int(sys.argv[3].split(".")[0])
fault_hook = Path(sys.argv[4]).resolve() if len(sys.argv) > 4 else None
repo = Path(__file__).resolve().parents[2]
parent.mkdir(parents=True, exist_ok=True)
root = Path(tempfile.mkdtemp(prefix="run-", dir=parent))
(parent / "latest.json").write_text(json.dumps({"path": str(root)}))
env = dict(os.environ, SDL_VIDEO_DRIVER="offscreen", SDL_VIDEODRIVER="offscreen",
           SDL_AUDIO_DRIVER="dummy", SDL_AUDIODRIVER="dummy", MESA_SHADER_CACHE_DISABLE="true")
env.pop("FREEJ_EDITOR_GPU_NV12", None)
forced = env.get("FREEJ_GPU_TEST_ICD")
if forced:
    env.update(VK_DRIVER_FILES=forced, VK_ICD_FILENAMES=forced)
media_env = {key: value for key, value in env.items() if key != "LD_LIBRARY_PATH"}
checks = []


def run(name, command, *, status=0, data=None, environment=env):
    command = list(map(str, command))
    result = subprocess.run(command, cwd=root, env=environment, input=data, capture_output=True, timeout=60)
    (root / f"{name}.stdout").write_bytes(result.stdout)
    (root / f"{name}.stderr").write_bytes(result.stderr)
    checks.append(dict(name=name, command=command, status=result.returncode,
                       parameters={key: environment[key] for key in ("FREEJ_EDITOR_GPU_NV12", "FREEJ_H264_ENCODER",
                                   "FREEJ_TEST_CAPTURE_NV12", "FREEJ_TEST_EXPORT_FAULT") if key in environment},
                       observed_at=datetime.now(timezone.utc).isoformat()))
    (root / "commands.json").write_text(json.dumps(checks, indent=2) + "\n")
    if status is not None:
        assert result.returncode == status, (name, result.returncode, result.stdout[-800:], result.stderr[-800:])
    return result


probe = run("probe", [cli, "--gpu=vulkan", "--gpu-info"], status=None)
if probe.returncode and not forced:
    print("Vulkan runtime unavailable. Set FREEJ_GPU_TEST_ICD to require an adapter.")
    sys.exit(77)
assert probe.returncode == 0 and b"draw=verified" in probe.stderr, probe.stderr[-800:]


def q(num, den=1):
    return dict(num=num, den=den)


def control(value):
    return dict(value=value, interpolation="linear", keys=[])


def save(name, value):
    path = root / f"{name}.json"
    path.write_text(json.dumps(value, indent=2))
    return path


def clip(name, track, first, end, at, transform, fade_in=0, fade_out=0):
    return dict(id=name, asset="video", track=track, stream=0, at=q(at, 25),
                range=dict(unit="frames", start=first, end=end),
                fade_in=q(fade_in, 25), fade_out=q(fade_out, 25), transform=transform)


pixels = bytes(value % 256 for t in range(10) for y in range(12) for x in range(16)
               for value in (x * 17 + y * 5 + t * 11, y * 21 + t * 9, x * 7 + y * 9 + t * 19))
run("video-fixture", ["ffmpeg", "-v", "error", "-f", "rawvideo", "-pix_fmt", "rgb24", "-s", "16x12",
                     "-framerate", "25", "-i", "-", "-c:v", "rawvideo", "-threads", "1", "source.mov"],
    data=pixels, environment=media_env)
rate = 48000
with wave.open(str(root / "audio.wav"), "wb") as audio:
    audio.setparams((1, 2, rate, 0, "NONE", "not compressed"))
    audio.writeframes(b"".join(struct.pack("<h", (i * 97) % 4096 - 2048) for i in range(9 * rate // 25)))

timeline = dict(
    format="freej-edit", version=2, id="export", revision=1,
    canvas=dict(width=20, height=18), cadence=q(25), audio=dict(sample_rate=rate, channels=1),
    assets=[dict(id="video", path="source.mov"), dict(id="audio", path="audio.wav")],
    tracks=[dict(id="lower", kind="video"), dict(id="upper", kind="video"), dict(id="sound", kind="audio")],
    clips=[
        clip("lower-clip", "lower", 0, 8, 0, dict(fit="fit", rotation=0, crop=None), fade_out=2),
        clip("upper-clip", "upper", 1, 6, 2, dict(fit="fill", rotation=90,
             crop=dict(x=1, y=2, width=13, height=9),
             controls=dict(x=control(-4), y=control(3), opacity=control(.65))), fade_in=2, fade_out=1),
        dict(id="audio-clip", asset="audio", track="sound", stream=0, at=q(0),
             range=dict(unit="time", start=q(0), end=q(9, 25)), fade_in=q(0), fade_out=q(0), transform=None),
    ],
)
cut = save("overlap", timeline)


def export(name, project, mode, *, preset="reference", allow=False, status=0, suffix=".mkv", environment=env):
    target = root / (name + suffix)
    stats = root / (name + ".jsonl")
    command = [cli, f"--frame-stats={stats}", f"--gpu={mode}", "edit", "render", project,
               "--preset", preset, "-o", target, "--json"]
    if allow:
        command.append("--allow-scripts")
    result = run(name, command, status=status, environment=environment)
    return target, json.loads(result.stdout), result.stderr


def capture(name, movie, video_size, samples):
    input_probe = run(name + "-packets", ["ffprobe", "-v", "error", "-show_packets", "-show_streams",
                      "-show_entries", "packet=stream_index,pts,dts,duration:stream=codec_name,time_base,codec_type",
                      "-of", "json", movie], environment=media_env)
    timing = json.loads(input_probe.stdout)
    rgba = run(name + "-rgba", ["ffmpeg", "-v", "error", "-i", movie, "-map", "0:v",
               "-fps_mode", "passthrough", "-pix_fmt", "rgba", "-threads", "1", "-f", "rawvideo", "-"],
               environment=media_env).stdout
    assert len(rgba) == video_size and set(rgba[3::4]) == {255}, name
    pcm = b""
    if samples:
        pcm = run(name + "-pcm", ["ffmpeg", "-v", "error", "-i", movie, "-map", "0:a", "-f", "f32le", "-"],
                  environment=media_env).stdout
        assert len(pcm) == samples * 4 and any(pcm), name
    return rgba, pcm, timing


def difference(a, b):
    assert len(a) == len(b) and a, (len(a), len(b))
    counts = Counter(abs(x - y) for x, y in zip(a, b))
    rank = (99 * len(a) + 99) // 100
    for delta, count in sorted(counts.items()):
        rank -= count
        if rank <= 0:
            p99 = delta
            break
    return max(counts), p99, sum(d * n for d, n in counts.items()) / len(a)


def compare_nv12(name, project, width, height, frames, samples, *, eligible=True, allow=False):
    opt_in = dict(env, FREEJ_H264_ENCODER="libx264", FREEJ_EDITOR_GPU_NV12="1",
                  LD_PRELOAD=str(fault_hook))
    logical = width * height * 3 // 2 * frames
    rgb = width * height * 4 * frames
    actual = ((width + 3) & ~3) * height * 3 // 2 * frames if eligible else rgb
    paths = {}
    captured = {}
    modes = [("off", True), ("vulkan", True)]
    if name == "overlap":
        modes.append(("vulkan", False))
    for mode, requested in modes:
        label = f"{name}-{mode}" + ("" if requested else "-default")
        tap = root / (label + ".pre-nv12")
        settings = dict(opt_in, FREEJ_TEST_CAPTURE_NV12=str(tap))
        if not requested:
            del settings["FREEJ_EDITOR_GPU_NV12"]
        movie, report, _ = export(label, project, mode, preset="h264", allow=allow, environment=settings)
        paths[label] = movie
        chosen = eligible and requested and mode == "vulkan"
        assert report["frames"] == report["video_encoder_submitted_frames"] == frames, report
        assert report["samples"] == samples and report["video_encoder"] == "libx264", report
        assert report["composition"] == ("cpu" if mode == "off" else "vulkan"), report
        assert report["video_encoder_nv12_input_copy_bytes"] == (logical if chosen else 0), report
        assert report["video_encoder_vaapi_uploads"] == report["video_encoder_vaapi_upload_bytes"] == 0, report
        if mode == "vulkan":
            assert report["video_encoder_surface_share_reason"] == "sdl-gpu-public-export-unavailable", report
            assert report["composition_gpu_frames"] == frames, report
            assert report["composition_gpu_nv12_frames"] == (frames if chosen else 0), report
            assert report["composition_gpu_readback_logical_bytes"] == (logical if chosen else rgb), report
            assert report["composition_gpu_readback_bytes"] == report["composition_gpu_readback_copy_bytes"] == (actual if chosen else rgb), report
        else:
            assert "video_encoder_surface_share_reason" not in report, report
        captured[label] = tap.read_bytes()
        assert len(captured[label]) == logical, (label, len(captured[label]), logical)
    for label, preencode in captured.items():
        assert difference(captured[f"{name}-off"], preencode)[0] <= (1 if eligible and label.endswith("-vulkan") else 0), label

    def decode(label, path):
        probe = json.loads(run(label + "-timing", ["ffprobe", "-v", "error", "-show_packets", "-show_streams",
            "-show_entries", "packet=stream_index,pts,dts,duration:stream=codec_name,pix_fmt,color_range,color_space,color_transfer,color_primaries,time_base",
            "-of", "json", path], environment=media_env).stdout)
        video = probe["streams"][0]
        assert video["codec_name"] == "h264" and video["pix_fmt"] == "yuv420p" and video["color_range"] == "tv", video
        assert video["color_space"] == video["color_transfer"] == video["color_primaries"] == "bt709", video
        packets = [packet for packet in probe["packets"] if packet["stream_index"] == 0]
        assert len(packets) == frames and all(p["pts"] == p["dts"] == 40 * i and p["duration"] == 40
                                              for i, p in enumerate(packets)), packets
        raw = run(label + "-decoded", ["ffmpeg", "-v", "error", "-i", path, "-map", "0:v:0", "-fps_mode",
            "passthrough", "-pix_fmt", "nv12", "-threads", "1", "-f", "rawvideo", "-"], environment=media_env).stdout
        assert len(raw) == logical, (label, len(raw), logical)
        pcm = run(label + "-audio", ["ffmpeg", "-v", "error", "-i", path, "-map", "0:a:0", "-f",
                  "f32le", "-"], environment=media_env).stdout if samples else b""
        assert len(pcm) == samples * 4, (label, len(pcm), samples)
        return raw, pcm, probe

    reference = decode(f"{name}-off", paths.pop(f"{name}-off"))
    for label, path in paths.items():
        output = decode(label, path)
        assert output[1:] == reference[1:], label
        maximum, p99, mean = difference(output[0], reference[0])
        if eligible and label.endswith("-vulkan"):
            # L1 CPU reference with +/-1 pre-encode controls reached 27/2/1.0.
            assert maximum <= 32 and p99 <= 3 and mean <= 1.0, (label, maximum, p99, mean)
        else:
            assert maximum == 0, (label, maximum)
        print(f"PASS {label}: {frames} frames, decoded max={maximum} p99={p99} mean={mean:.6f}, "
              f"matched colour metadata, timestamps and {samples} PCM samples")


if len(sys.argv) > 5 and sys.argv[5] == "--nv12":
    presets = json.loads(run("presets", [cli, "edit", "render", "--preset", "list", "--json"]).stdout)
    if "libx264" not in presets["presets"]["h264"]["registered_encoders"]:
        print("libx264 unavailable for native NV12 delivery comparison")
        sys.exit(77)
    compare_nv12("overlap", cut, 20, 18, 9, 9 * rate // 25)
    padded = copy.deepcopy(timeline)
    padded["canvas"]["width"] = 22
    compare_nv12("padded", save("padded", padded), 22, 18, 9, 9 * rate // 25)
    short = copy.deepcopy(timeline)
    short["canvas"]["height"] = 8
    compare_nv12("short", save("short", short), 20, 8, 9, 9 * rate // 25, eligible=False)
    for filename in ("live.yaml", "show.js"):
        shutil.copyfile(repo / "doc/windows-sdk" / filename, root / filename)
    compare_nv12("live", root / "live.yaml", 320, 192, 100, 0, allow=True)

    off, _, _ = export("lossless-off", cut, "off")
    vulkan, report, _ = export("lossless-vulkan", cut, "vulkan", environment=dict(env, FREEJ_EDITOR_GPU_NV12="1"))
    assert report["video_encoder"] == "ffv1" and report["composition_gpu_nv12_frames"] == 0, report
    assert report["composition_gpu_readback_bytes"] == 9 * 20 * 18 * 4, report
    assert off.read_bytes() == vulkan.read_bytes(), "opt-in changed FFV1, PCM or timing"

    destination = root / "cancelled-nv12.mkv"
    previous = b"previous delivery bytes"
    destination.write_bytes(previous)
    _, report, log = export("cancelled-nv12", cut, "vulkan", preset="h264", status=2,
                           environment=dict(env, FREEJ_H264_ENCODER="libx264", FREEJ_EDITOR_GPU_NV12="1",
                                            FREEJ_TEST_EXPORT_FAULT="cancel-write", LD_PRELOAD=str(fault_hook)))
    assert b"export fault cancel-write at picture 1" in log and report["error"]["code"] == "interrupted", report
    assert destination.read_bytes() == previous and not list(root.glob(".cancelled-nv12.mkv.freej-*"))
    print("PASS NV12 opt-in preserved lossless output and cancellation preserved the previous destination")
    sys.exit(0)


def compare(name, project, width, height, expected_draws, samples=0, allow=False, expected_pixels=None):
    cpu_name, gpu_name = name + "-cpu", name + "-gpu"
    cpu, reference, cpu_log = export(cpu_name, project, "off", allow=allow)
    gpu, result, gpu_log = export(gpu_name, project, "vulkan", allow=allow)
    frames = len(expected_draws)
    cpu_fallback_frames = expected_draws.count(None)
    submitted_draws = sum(draws or 0 for draws in expected_draws)
    for report, backend, gpu_count, draw_count in (
            (reference, "cpu", 0, 0), (result, "vulkan", frames - cpu_fallback_frames, submitted_draws)):
        assert report["frames"] == frames and report["samples"] == samples, report
        assert (report["composition"], report["composition_gpu_frames"], report["composition_gpu_draws"],
                report["video_encoder"]) == (backend, gpu_count, draw_count, "ffv1"), report
    assert reference["composition_reason"] == "off" and "composition_reason" not in result
    assert result.get("composition_cpu_fallback_frames", 0) == cpu_fallback_frames, result
    if not cpu_fallback_frames:
        assert result["composition_gpu_peak_in_flight"] == min(frames, 3), result
    for label, draws in ((cpu_name, []), (gpu_name, [(n, draws or 0) for n, draws in enumerate(expected_draws)])):
        rows = [json.loads(line) for line in (root / (label + ".jsonl")).read_text().splitlines()]
        submitted = [(row["source_frame"], row["counts"]["calls"]) for row in rows
                     if row["type"] == "span" and row["stage"] == "cpu_submit"]
        assert submitted == draws, (label, submitted, draws)
        assert rows[-1]["status"] == 0 and rows[-1]["dropped_spans"] == 0, label
    cpu_pixels, cpu_pcm, cpu_timing = capture(cpu_name, cpu, width * height * 4 * frames, samples)
    gpu_pixels, gpu_pcm, gpu_timing = capture(gpu_name, gpu, width * height * 4 * frames, samples)
    assert cpu_pixels == gpu_pixels, name + " RGBA"
    if expected_pixels is not None:
        assert gpu_pixels == expected_pixels, name + " source RGB"
    assert cpu_pcm == gpu_pcm, name + " PCM"
    assert cpu_timing == gpu_timing, name + " packet timestamps"
    video = [packet for packet in gpu_timing["packets"] if packet["stream_index"] == 0]
    assert [packet["pts"] for packet in video] == [i * 40 for i in range(frames)], video
    assert all(packet["duration"] == 40 for packet in video), video
    if samples:
        audio = [packet for packet in gpu_timing["packets"] if packet["stream_index"] == 1]
        assert audio and audio[0]["pts"] == 0 and sum(packet["duration"] for packet in audio) == frames * 40, audio
    print(f"PASS {name}: {frames} frames, {submitted_draws} submitted draws, {samples} PCM samples, "
          f"exact RGBA {hashlib.sha256(gpu_pixels).hexdigest()} and packet timestamps")
    return cpu_log, gpu_log


compare("overlap", cut, 20, 18, [1, 1, 2, 2, 2, 2, 2, 1, 0], 9 * rate // 25)

decorated = copy.deepcopy(timeline)
decorated["assets"].append(dict(id="upper-asset", path="source.mov"))
decorated["clips"][1]["asset"] = "upper-asset"
overlays(root, decorated, "video", "lower-clip")
decorated_path = save("overlays", decorated)
compare("overlays", decorated_path, 64, 48, [2, 4, 5, 5, 3, 2, 2, 1, 0], 9 * rate // 25)
faded = copy.deepcopy(decorated)
faded["picture_fade_out"] = q(6, 25)
compare("picture-fade", save("picture-fade", faded), 64, 48, [2, 4, 5, 5, 4, 3, 3, 2, 1], 9 * rate // 25)
graded = copy.deepcopy(faded)
graded["effects"] = [
    dict(id="export-grade", plugin="native:brightness", bypass=False, parameters=dict(amount=control(.2))),
    dict(id="export-blur", plugin="native:gaussian-blur", bypass=False,
         parameters=dict(radius=dict(value=2, interpolation="hold", keys=[]))),
]
graded_path = save("native-effects", graded)
graded_cpu, _, _ = export("native-effects-cpu", graded_path, "off")
graded_vulkan, graded_report, _ = export("native-effects-vulkan", graded_path, "vulkan")
effects_expected = os.environ.get("FREEJ_EDITOR_TEST_EFFECTS")
if effects_expected is not None:
    assert graded_report["composition"] == ("vulkan" if effects_expected == "1" else "cpu"), graded_report
if graded_report["composition"] == "vulkan":
    # One colour and two spatial draws per frame. Opaque export still
    # publishes the completed effect view once, with or without picture gain.
    assert graded_report["composition_gpu_draws"] == 24 + 4 * 9, graded_report
    assert graded_report["composition_gpu_frames"] == 9, graded_report
else:
    assert graded_report["composition_gpu_draws"] == 0, graded_report
    assert graded_report["composition_reason"] == "editor-effects-disabled", graded_report
size, audio_samples = 64 * 48 * 4 * 9, 9 * rate // 25
assert capture("native-effects-cpu", graded_cpu, size, audio_samples) == capture(
    "native-effects-vulkan", graded_vulkan, size, audio_samples)
plain = copy.deepcopy(decorated)
for key in ("titles", "design", "subtitle_style", "subtitle_attachments"):
    del plain[key]
_, plain_report, _ = export("artwork-only", save("artwork-only", plain), "vulkan")
_, overlay_report, _ = export("overlay-upload-count", decorated_path, "vulkan")
canvas_bytes = 64 * 48 * 4
assert overlay_report["composition_gpu_readback_bytes"] == 9 * canvas_bytes, overlay_report
assert overlay_report["composition_gpu_source_upload_bytes"] == (
    plain_report["composition_gpu_source_upload_bytes"] + 4 * canvas_bytes), (plain_report, overlay_report)


for width, height in ((2, 4), (4, 2), (3, 4), (4, 3), (1, 4), (4, 1)):
    name = f"tiny-{width}x{height}"
    source = name + ".mov"
    colors = [(20 + 13 * x, 47 + 11 * y, 191 - 3 * x - 5 * y)
              for y in range(height) for x in range(width)]
    rgb = bytes(channel for color in colors for channel in color)
    rgba = bytes(channel for color in colors for channel in (*color, 255))
    run(name + "-fixture", ["ffmpeg", "-v", "error", "-f", "rawvideo", "-pix_fmt", "rgb24",
                           "-s", f"{width}x{height}", "-framerate", "25", "-i", "-",
                           "-c:v", "qtrle", "-threads", "1", source], data=rgb, environment=media_env)
    decoded_source = run(name + "-fixture-pixels", ["ffmpeg", "-v", "error", "-i", source,
                         "-pix_fmt", "rgb24", "-threads", "1", "-f", "rawvideo", "-"],
                         environment=media_env).stdout
    assert decoded_source == rgb, name + " fixture RGB"
    tiny = save(name, dict(format="freej-edit", version=2, id=name, revision=1,
                           canvas=dict(width=width, height=height), cadence=q(25),
                           audio=timeline["audio"], assets=[dict(id="video", path=source)],
                           tracks=[dict(id="picture", kind="video")],
                           clips=[clip("picture-clip", "picture", 0, 1, 0, dict(fit="fit", rotation=0, crop=None))]))
    if min(width, height) == 1 and avcodec_major == 60:
        for mode in ("off", "vulkan"):
            target, report, _ = export(name + "-" + mode, tiny, mode, status=2)
            assert report["error"]["code"] == "unavailable_capability", report
            assert report["error"]["field"] == "/canvas" and not target.exists(), report
        print(f"PASS {name}: FFmpeg 6 refused unsafe lossless export before creating an output")
    else:
        compare(name, tiny, width, height, [1], expected_pixels=rgba)

for mode in ("off", "vulkan"):
    bundle = root / ("cut-preview-" + mode)
    report = json.loads(run(bundle.name, [cli, "--gpu=" + mode, "edit", "preview", cut, "--around", "upper-clip",
                                         "--context-frames", "1", "-o", bundle, "--json"]).stdout)
    media = report["media"]
    assert media["composition"] == ("cpu" if mode == "off" else "vulkan"), media
    assert media["frames"] == 3 and media["first_frame"] == 1, media
    assert media["composition_gpu_draws"] == (0 if mode == "off" else 5), media
assert (root / "cut-preview-vulkan/preview.mkv").read_bytes() == (root / "cut-preview-off/preview.mkv").read_bytes()
print("PASS ranged cut preview used the same exported pixels and selected compositor")

for filename in ("live.yaml", "show.js"):
    shutil.copyfile(repo / "doc/windows-sdk" / filename, root / ("cut.yaml" if filename == "live.yaml" else filename))
compare("yaml", root / "cut.yaml", 320, 192, [1] * 100, allow=True)

no_vulkan = dict(env, VK_DRIVER_FILES=str(root / "absent-icd.json"),
                 VK_ICD_FILENAMES=str(root / "absent-icd.json"))
for prefix, reason in (([], "off"), (["--gpu=vulkan"], "editor-show")):
    target = root / ("standalone-" + reason + ".mkv")
    report = json.loads(run("standalone-" + reason,
                           [cli, *prefix, "edit", "render", "--show", "show.js", "--size", "320", "192",
                            "--fps", "25", "--duration", "1", "-o", target, "--json"],
                           environment=no_vulkan).stdout)
    assert (report["composition"], report["composition_reason"], report["composition_gpu_frames"],
            report["composition_gpu_draws"], report["video_encoder"], report["frames"]) == (
                "cpu", reason, 0, 0, "ffv1", 25), report
assert (root / "standalone-off.mkv").read_bytes() == (root / "standalone-editor-show.mkv").read_bytes()
print("PASS standalone output stayed on CPU with the default and explicit Vulkan request")

script = fixture(root, "ticks", "0x162938ff")
saved = script_project(root, "ticks", script, "nearest")
cpu_log, gpu_log = compare("ticks", saved, 16, 16, [1] * 4, allow=True)
expected_ticks = [f"TICK ticks {n}".encode() for n in range(4)]
assert [line for line in gpu_log.splitlines() if line.startswith(b"TICK ")] == expected_ticks
assert [line for line in cpu_log.splitlines() if line.startswith(b"TICK ")] == expected_ticks
animated = json.loads(saved.read_text())
animated["canvas"] = {"width": 64, "height": 48}
animated["titles"] = titles(root)
cpu_log, gpu_log = compare("animated-titles", save("animated-titles", animated), 64, 48,
                           [2, 3, 3, 3], allow=True)
for log in (cpu_log, gpu_log):
    assert [line for line in log.splitlines() if line.startswith(b"TICK ")] == expected_ticks
target, result, log = export("denied", saved, "vulkan", status=2)
assert result["error"]["code"] == "authorization_required" and b"TICK " not in log and not target.exists(), result
print("PASS shared script cadence and refusal without evaluating a callback")

unsupported = copy.deepcopy(timeline)
for clip_entry in unsupported["clips"][:2]:
    clip_entry["transform"]["sampling"] = "lanczos"
unsupported_project = save("lanczos", unsupported)
hybrid = copy.deepcopy(timeline)
hybrid_clip = hybrid["clips"][1]
hybrid_clip["transform"]["sampling"] = "lanczos"
compare("hybrid-rational-gain", save("hybrid-rational-gain", hybrid), 20, 18,
        [1, 1, None, None, None, None, None, 1, 0], 9 * rate // 25)
hybrid_clip["transform"]["controls"]["opacity"] = control(1)
hybrid_clip["fade_in"] = hybrid_clip["fade_out"] = q(0)
compare("hybrid-lanczos", save("hybrid-lanczos", hybrid), 20, 18,
        [1, 1, 2, 2, 2, 2, 2, 1, 0], 9 * rate // 25)
for name, project, preset, reason, codec, suffix in (
        ("lanczos", unsupported_project, "reference", "editor-lanczos", "ffv1", ".mkv"),
        ("webm", cut, "webm-sdr", "editor-color-policy", "libvpx-vp9", ".webm")):
    output, report, _ = export(name, project, "vulkan", preset=preset, suffix=suffix)
    reference, cpu_report, _ = export(name + "-reference", project, "off", preset=preset, suffix=suffix)
    assert (report["composition"], report["composition_reason"], report["composition_gpu_frames"],
            report["composition_gpu_draws"], report["video_encoder"]) == ("cpu", reason, 0, 0, codec), report
    assert report["frames"] == cpu_report["frames"] == 9 and output.stat().st_size, report
    assert output.read_bytes() == reference.read_bytes(), name + " fallback differed from explicit CPU delivery"
    print(f"PASS {name} CPU fallback preserved the {codec} encoder and frame count")

blocked = root / "interrupt.js"
blocked.write_text("""
    let layer = new GeometryLayer(16, 16);
    add_layer(layer); layer.start();
    on_show_frame(() => {
        if (show_time().frame === 1) {
            echo("RENDER_SHOW_ENTERED");
            while (true) {}
        }
        layer.draw(g => g.clear(0x102030ff));
    });
""")
saved = script_project(root, "interrupt", blocked, "nearest")
destination = root / "interrupted.mkv"
previous = b"previous delivery bytes"
destination.write_bytes(previous)
stats = root / "interrupt.jsonl"
interrupt_command = [cli, f"--frame-stats={stats}", "--gpu=vulkan", "edit", "render", saved, "--allow-scripts",
                     "-o", destination, "--json"]
interrupt_cli(interrupt_command, root, env, "interrupt", 2, ".interrupted.mkv.freej-*")
checks.append(dict(name="interrupt", command=list(map(str, interrupt_command)), status=2,
                   observed_at=datetime.now(timezone.utc).isoformat()))
(root / "commands.json").write_text(json.dumps(checks, indent=2) + "\n")
assert destination.read_bytes() == previous
spans = [json.loads(line) for line in stats.read_text().splitlines()]
assert [(span["source_frame"], span["counts"]["calls"]) for span in spans
        if span["type"] == "span" and span["stage"] == "cpu_submit"] == [(0, 1)]
print("PASS interruption after a submitted Vulkan frame settled and preserved the previous delivery")

if fault_hook is not None:
    destination = root / "failed-export.mkv"
    destination.write_bytes(previous)
    for mode, marker, error in (
            ("fail-write", "at picture 1", "output_error"),
            ("cancel-write", "at picture 1", "interrupted"),
            ("fail-final-picture", "at picture 9", "output_error"),
            ("fail-trailer", "at mux drain", "output_error"),
            ("cancel-trailer", "at mux drain", "interrupted")):
        failure_env = dict(env, LD_PRELOAD=str(fault_hook), FREEJ_TEST_EXPORT_FAULT=mode)
        result = run(mode, [cli, "--gpu=vulkan", "edit", "render", cut,
                            "-o", destination, "--json"], status=2, environment=failure_env)
        assert f"export fault {mode} {marker}".encode() in result.stderr, result.stderr[-800:]
        assert json.loads(result.stdout)["error"]["code"] == error, result.stdout
        assert destination.read_bytes() == previous and not list(root.glob(".failed-export.mkv.freej-*")), mode
    recovered, report, _ = export("after-failures", cut, "vulkan")
    assert report["composition"] == "vulkan" and report["frames"] == 9
    assert capture("after-failures", recovered, 20 * 18 * 4 * 9, 9 * rate // 25) == \
        capture("before-failures", root / "overlap-gpu.mkv", 20 * 18 * 4 * 9, 9 * rate // 25)
    print("PASS write, final-picture and mux drain failures preserved the destination and a repeat matched exactly")
