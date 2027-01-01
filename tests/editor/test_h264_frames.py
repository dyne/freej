# SPDX-License-Identifier: GPL-3.0-or-later
import json
import os
from fractions import Fraction
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile


driver, freej = map(lambda arg: Path(arg).resolve(), sys.argv[1:])
repo = Path(__file__).resolve().parents[2]
ffmpeg, ffprobe = (shutil.which(tool) for tool in ("ffmpeg", "ffprobe"))
assert ffmpeg and ffprobe, "independent FFmpeg and ffprobe are required"
width, height, count = 128, 32, 17
rate = Fraction(30000, 1001)
sample_rate = 48000
raster = f"{width}x{height}"
colors = [(255, 255, 255), (255, 255, 0), (0, 255, 255), (0, 255, 0),
          (255, 0, 255), (255, 0, 0), (0, 0, 255), (0, 0, 0)]
# With the wide constant bars aligned to the codec's macroblocks, a maximum
# error of 12 code values per channel allows quantisation and still detects a
# range, colour matrix, channel ordering or frame identity error.
decoded_tolerance = 12
env = {**os.environ, "FREEJ_H264_ENCODER": "libx264",
       "SDL_VIDEODRIVER": "dummy", "SDL_AUDIODRIVER": "dummy"}
requested_device = env.get("FREEJ_TEST_VAAPI_DEVICE")
media_env = {key: value for key, value in env.items() if key != "LD_LIBRARY_PATH"}


def run(*args, input=None):
    child_env = media_env if args[0] in (ffmpeg, ffprobe) else env
    result = subprocess.run(args, cwd=root, env=child_env, input=input, capture_output=True, timeout=20)
    assert result.returncode == 0, (args, result.stdout[-2000:], result.stderr[-4000:])
    return result.stdout


def bars(frame, alpha=False):
    return b"".join(bytes((*colors[(column // 16 + frame) % len(colors)], 211)
                          if alpha else colors[(column // 16 + frame) % len(colors)])
                    for column in range(width)) * height


def raw_args(pixel_format):
    return ("-f", "rawvideo", "-pixel_format", pixel_format, "-video_size", raster, "-framerate", str(rate))


def reference_nv12(pictures):
    return run(ffmpeg, "-v", "error", *raw_args("rgb24"), "-i", "-",
               "-vf", "scale=in_range=pc:out_range=tv:out_color_matrix=bt709:flags=bicubic+bitexact",
               "-pix_fmt", "nv12", "-threads", "1", "-f", "rawvideo", "-", input=pictures)


def decode_video(file, pixel_format):
    return run(ffmpeg, "-v", "error", "-i", file, "-map", "0:v:0", "-fps_mode", "passthrough",
               "-pix_fmt", pixel_format, "-threads", "1", "-f", "rawvideo", "-")


def encode_report(file, expected_video, expected_audio):
    info = json.loads(run(ffprobe, "-v", "error", "-show_streams", "-show_format",
                          "-show_packets", "-of", "json", file))
    streams = info["streams"]
    assert [s["codec_name"] for s in streams] == [expected_video, *expected_audio], streams
    video = streams[0]
    assert (video["width"], video["height"], Fraction(video["avg_frame_rate"])) == (width, height, rate)
    base = Fraction(video["time_base"])
    packets = [packet for packet in info["packets"] if packet["stream_index"] == 0]
    assert len(packets) == count, len(packets)
    stamps = [int(packet["pts"]) * base for packet in packets]
    assert stamps == sorted(set(stamps)) and stamps[0] == 0, stamps
    assert all(abs(actual - n / rate) <= base / 2 for n, actual in enumerate(stamps)), stamps
    duration = Fraction(info["format"]["duration"])
    assert abs(duration - count / rate) <= base, duration
    if expected_video == "h264":
        assert [video[key] for key in ("color_range", "color_space", "color_transfer", "color_primaries")] == [
            "tv", "bt709", "bt709", "bt709"], video
    return {"video": expected_video, "audio": expected_audio, "packets": len(packets),
            "duration": str(duration), "first_pts": str(stamps[0]), "last_pts": str(stamps[-1]),
            "rate": str(rate), "time_base": str(base)}


def compare_decoded(file, expected):
    actual = decode_video(file, "nv12")
    assert len(actual) == len(expected), (len(actual), len(expected))
    error = max(abs(a - b) for a, b in zip(actual, expected, strict=True))
    assert error <= decoded_tolerance, (file, error, decoded_tolerance)
    return error


with tempfile.TemporaryDirectory(prefix="freej-h264-frames-", dir=Path.cwd()) as temp:
    root = Path(temp)
    software = b"libx264 unavailable in this profile" not in run(driver, root)
    rgb = b"".join(bars(n) for n in range(count))
    nv12 = reference_nv12(rgb)
    first_frame_size = width * height * 3 // 2
    assert (root / "preencode.nv12").read_bytes() == nv12[:first_frame_size], "BT.709 pre-encode samples differ"
    assert decode_video("direct-reference.mkv", "rgba") == b"".join(bars(n, alpha=True) for n in range(count))
    print(json.dumps({"preencode": "exact BT.709 limited-range NV12", "samples": first_frame_size,
                      "direct_ffv1_rgba": "exact", "software_encoder_registered": software}))
    if not software:
        print(json.dumps({"vaapi_hardware": "unverified", "reason": "libx264 comparison encoder unavailable"}))
        if requested_device:
            raise RuntimeError("requested VA-API test requires libx264 for comparison")
        sys.exit(0)

    direct = encode_report("direct.mkv", "h264", [])
    direct["max_nv12_error"] = compare_decoded("direct.mkv", nv12)
    print(json.dumps({"direct": direct, "delayed_packet": True}))

    sample_count = int(count / rate * sample_rate) + sample_rate
    pcm = root / "source.s16"
    pcm.write_bytes(b"".join(struct.pack("<hh", n % 173 - 86, 86 - n % 173) for n in range(sample_count)))
    raw = root / "source.rgb"
    raw.write_bytes(rgb)
    run(ffmpeg, "-v", "error", *raw_args("rgb24"), "-i", raw,
        "-f", "s16le", "-ar", str(sample_rate), "-ac", "2", "-i", pcm,
        "-map", "0:v:0", "-map", "1:a:0", "-c:v", "rawvideo", "-c:a", "pcm_s16le", "-threads", "1",
        "source.mov")
    doc = json.loads((repo / "doc/editor-example.json").read_text())
    doc["assets"][0]["path"] = "source.mov"
    doc["canvas"] = {"width": width, "height": height}
    doc["cadence"] = {"num": rate.numerator, "den": rate.denominator}
    doc["clips"][0].update(audio_stream=1, range={"unit": "frames", "start": 0, "end": count})
    project = root / "project.json"
    project.write_text(json.dumps(doc))
    target = root / "edit.mkv"
    reference = root / "edit-reference.mkv"
    target.write_bytes(b"replace only after successful drain")
    for preset, path in (("reference", reference), ("h264", target)):
        report = json.loads(run(freej, "edit", "render", project, "--preset", preset, "--json", "-o", path))
        assert report["frames"] == count and report["audio_codec"] == "pcm_f32le", report
        if preset == "h264":
            assert report["video_encoder"] == "libx264", report
            assert report["video_encoder_submitted_frames"] == count, report
            assert report["video_encoder_vaapi_uploads"] == report["video_encoder_vaapi_upload_bytes"] == 0, report
            expected_samples = report["samples"]
    assert decode_video(reference, "rgb24") == rgb
    edit = encode_report(target, "h264", ["pcm_f32le"])
    edit["max_nv12_error"] = compare_decoded(target, nv12)
    reference_pcm, actual_pcm = (run(ffmpeg, "-v", "error", "-i", path, "-map", "0:a:0",
                                     "-f", "f32le", "-") for path in (reference, target))
    assert actual_pcm == reference_pcm and len(actual_pcm) == expected_samples * 2 * 4
    edit["pcm_samples_per_channel"] = expected_samples
    print(json.dumps({"saved_edit": edit, "reference_pcm": "exact"}))

    destination = root / "cancelled.mkv"
    destination.write_bytes(b"previous output")
    run(driver, project, destination)
    assert destination.read_bytes() == b"previous output" and not list(root.glob(".cancelled.mkv.freej-*"))
    print("Interrupted staged edit and abandoned direct show both cleaned up")

    capabilities = json.loads(run(freej, "edit", "render", "--preset", "list", "--json"))
    registered = capabilities["presets"]["h264"]["registered_encoders"]
    devices = [Path(requested_device)] if requested_device else [
        path for path in sorted(Path("/dev/dri").glob("renderD*")) if os.access(path, os.R_OK | os.W_OK)]
    if "h264_vaapi" not in registered:
        if requested_device:
            raise RuntimeError("requested VA-API test but h264_vaapi is unavailable")
        devices = []
    real_hardware = False
    for device in devices:
        device_env = {**env, "FREEJ_H264_ENCODER": "h264_vaapi", "FREEJ_H264_VAAPI_DEVICE": str(device)}
        show_output = root / "vaapi-show.mkv"
        show = subprocess.run([driver, "--vaapi", show_output], cwd=root, env=device_env,
                              capture_output=True, timeout=30)
        if show.returncode and not requested_device and b"cannot open H.264 encoder (h264_vaapi)" in show.stderr:
            assert not show_output.exists() and not (root / "vaapi-show.mkv.freej-part").exists()
            print(json.dumps({"vaapi_device": str(device), "opened": False}))
            continue
        assert show.returncode == 0, show.stderr
        assert (f"encoder=h264_vaapi frames={count} vaapi_uploads={count} "
                f"vaapi_upload_bytes={len(nv12)}").encode() in show.stderr, show.stderr
        assert encode_report(show_output, "h264", []) == {
            key: value for key, value in direct.items() if key != "max_nv12_error"}
        show_error = compare_decoded(show_output, nv12)

        edit_output = root / "vaapi-edit.mkv"
        rendered = subprocess.run([freej, "edit", "render", project, "--preset", "h264", "--json", "-o", edit_output],
                                  cwd=root, env=device_env, capture_output=True, timeout=30)
        assert rendered.returncode == 0, (rendered.stdout, rendered.stderr)
        report = json.loads(rendered.stdout)
        assert report["video_encoder"] == "h264_vaapi", report
        assert report["video_encoder_submitted_frames"] == report["video_encoder_vaapi_uploads"] == count, report
        assert report["video_encoder_vaapi_upload_bytes"] == len(nv12), report
        assert encode_report(edit_output, "h264", ["pcm_f32le"]) == {
            key: value for key, value in edit.items() if key not in ("max_nv12_error", "pcm_samples_per_channel")}
        edit_error = compare_decoded(edit_output, nv12)
        assert run(ffmpeg, "-v", "error", "-i", edit_output, "-map", "0:a:0", "-f", "f32le", "-") == actual_pcm
        print(json.dumps({"vaapi_device": str(device), "decoded": True, "show_max_nv12_error": show_error,
                          "edit_max_nv12_error": edit_error, "reference_pcm": "exact"}))
        real_hardware = True
        break
    if not real_hardware:
        print(json.dumps({"vaapi_hardware": "unverified", "registered": "h264_vaapi" in registered,
                          "candidate_nodes": [str(path) for path in devices]}))
