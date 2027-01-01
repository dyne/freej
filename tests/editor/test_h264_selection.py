# SPDX-License-Identifier: GPL-3.0-or-later
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


driver, freej = map(lambda arg: Path(arg).resolve(), sys.argv[1:])
subprocess.run([driver], check=True, timeout=10)

env = {**os.environ, "SDL_VIDEODRIVER": "dummy", "SDL_AUDIODRIVER": "dummy"}
for name in ("DISPLAY", "WAYLAND_DISPLAY", "FREEJ_H264_VAAPI_DEVICE", "FREEJ_H264_ENCODER"):
    env.pop(name, None)
with tempfile.TemporaryDirectory(prefix="freej-h264-selection-", dir=Path.cwd()) as temp:
    root = Path(temp)
    script = root / "show.js"
    script.write_text("run(0.1);\n")
    destination = root / "existing.mkv"
    destination.write_bytes(b"previous output")
    project = Path(__file__).resolve().parents[2] / "doc/windows-sdk/live.yaml"
    cases = (["--show", script, "--size", "64", "48", "--fps", "25", "--duration", "0.12"],
             [project, "--allow-scripts"])
    presets = subprocess.run([freej, "edit", "render", "--preset", "list", "--json"],
                             cwd=root, env=env, check=True, capture_output=True, timeout=10)
    registered = json.loads(presets.stdout)["presets"]["h264"]["registered_encoders"]
    vaapi_registered = "h264_vaapi" in registered

    def reject(settings, reason):
        for args in cases:
            for output in (destination, root / "new.mkv"):
                command = [freej, "edit", "render", *args, "--preset", "h264", "--json", "-o", output]
                result = subprocess.run(command, cwd=root, env=settings, capture_output=True, timeout=10)
                assert result.returncode != 0, result.stdout
                assert reason.encode() in result.stdout, (result.stdout, result.stderr)
                assert not json.loads(result.stdout)["ok"]
                assert b"FreeJ video encoder=" not in result.stderr, result.stderr
                assert b"FreeJ H.264 submission:" not in result.stderr, result.stderr
                assert set(root.iterdir()) == {script, destination}
                assert destination.read_bytes() == b"previous output"

        pending = root / "direct.mkv.freej-part"
        pending.mkdir()
        sentinel = pending / "sentinel"
        sentinel.write_bytes(b"pending output")
        subprocess.run([driver, root / "direct.mkv", reason], cwd=root, env=settings, check=True, timeout=10)
        assert sentinel.read_bytes() == b"pending output"
        assert not (root / "direct.mkv").exists()
        sentinel.unlink()
        pending.rmdir()

    reject({**env, "FREEJ_H264_ENCODER": "invalid"}, "invalid FREEJ_H264_ENCODER (invalid)")

    def automatic(settings, opt_in):
        for route, args in enumerate(cases):
            output = root / f"auto-{route}.mkv"
            result = subprocess.run([freej, "edit", "render", *args, "--preset", "h264", "--json", "-o", output],
                                    cwd=root, env=settings, capture_output=True, timeout=20)
            assert result.returncode == 0, (result.stdout, result.stderr)
            report = json.loads(result.stdout)
            assert report["video_encoder"] in registered and report["video_encoder"] != "h264_vaapi", report
            assert report["video_encoder_submitted_frames"] == report["frames"] > 0, report
            assert report["video_encoder_vaapi_uploads"] == report["video_encoder_vaapi_upload_bytes"] == 0, report
            if opt_in and report["video_encoder"] == "libx264":
                assert b"h264_vaapi: open VA-API device" in result.stderr, result.stderr
            if not opt_in:
                assert b"h264_vaapi:" not in result.stderr, result.stderr
            output.unlink()

    no_render_node = not any(Path("/dev/dri").glob("renderD*"))
    default_verified = False
    if vaapi_registered:
        profiles = [{"FREEJ_H264_VAAPI_DEVICE": "/dev/null"}]
        if no_render_node:
            profiles.append({})
        for profile in profiles:
            reject({**env, **profile, "FREEJ_H264_ENCODER": "h264_vaapi"}, "h264_vaapi: open VA-API device")
            if "libx264" in registered:
                automatic({**env, **profile, "FREEJ_H264_ENCODER": "auto"}, opt_in=True)
        if "libx264" in registered:
            automatic({**env, **profiles[0]}, opt_in=False)
            automatic({**env, **profiles[0], "FREEJ_H264_ENCODER": ""}, opt_in=False)
            default_verified = True
    print(json.dumps({"registered_encoders": registered, "render_node_present": not no_render_node,
                      "rejected_node": "tested" if vaapi_registered else "encoder unavailable",
                      "implicit_order_with_vaapi_registered": "tested" if default_verified else "not exercised",
                      "no_device": "tested" if vaapi_registered and no_render_node else "not exercised"}))
