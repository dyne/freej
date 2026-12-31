"""Compare the rehearsal SDL compositor with decoded FFV1 and inspect PCM samples."""
import array
import json
import os
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
from time import monotonic, sleep
import wave

freej, rehearsal = map(lambda path: Path(path).resolve(), sys.argv[1:])
fixture = Path(__file__).with_name("show-delivery.js").resolve()
ffmpeg, ffprobe = (shutil.which(tool) for tool in ("ffmpeg", "ffprobe"))
if not (ffmpeg and ffprobe):
    print("show delivery parity requires ffmpeg and ffprobe")
    sys.exit(77)

# The system fixture tools use the system FFmpeg libraries. FreeJ and the
# rehearsal driver still need the compatibility SDK from the test environment.
media_tools_env = dict(os.environ)
media_tools_env.pop("LD_LIBRARY_PATH", None)


def run(*args, env=None, ok=True):
    if env is None and args[0] in (ffmpeg, ffprobe):
        env = media_tools_env
    done = subprocess.run(args, cwd=root, env=env, capture_output=True, timeout=100)
    assert (done.returncode == 0) == ok, (args, done.stdout[-4000:], done.stderr[-4000:])
    return done.stdout


def edit(*args, ok=True):
    return json.loads(run(freej, "edit", *args, "--json", env=headless, ok=ok))


def rgb_frames(output):
    return run(ffmpeg, "-v", "error", "-i", output, "-an", "-vf",
               r"select=eq(n\,0)+eq(n\,15)+eq(n\,30)+eq(n\,60)", "-fps_mode", "passthrough",
               "-threads", "1", "-f", "rawvideo", "-pix_fmt", "rgb24", "-")


def decoded_pcm(output):
    pcm = array.array("f", run(ffmpeg, "-v", "error", "-i", output, "-vn", "-f", "f32le", "-"))
    if sys.byteorder != "little":
        pcm.byteswap()
    return pcm


def assert_pcm(output, quantized=False):
    pcm = decoded_pcm(output)
    assert len(pcm) == 13 * rate, len(pcm)
    assert pcm[rate - 1] == base and pcm[rate] == 0.5
    assert pcm[2 * rate - 1] == base and pcm[2 * rate] == -0.5
    for sample in (499199, 499200, 499201, 555600, 611999, 612000, 612001):
        gain = min(1.0, max(0.0, (612000 - sample) / (612000 - 499200)))
        tolerance = 2 ** -24 + 1e-8 if quantized else 1e-8
        assert abs(pcm[sample] - base * gain) < tolerance, (sample, pcm[sample])
    assert not any(pcm[612000:])
    return pcm


with tempfile.TemporaryDirectory(prefix="freej-show-delivery-", dir=Path.cwd()) as temp:
    root = Path(temp)
    headless = {**os.environ, "SDL_VIDEODRIVER": "freej-invalid-driver",
                "SDL_AUDIODRIVER": "freej-invalid-driver"}
    for display in ("DISPLAY", "WAYLAND_DISPLAY"):
        headless.pop(display, None)
    live = {**headless, "SDL_VIDEODRIVER": "dummy", "SDL_AUDIODRIVER": "dummy"}
    rate = 48000
    base = 4096 / 32768
    samples = array.array("h", [4096]) * (rate * 13)
    samples[rate], samples[2 * rate] = 16384, -16384
    if sys.byteorder != "little":
        samples.byteswap()
    with wave.open(str(root / "signal.wav"), "wb") as wav:
        wav.setparams((1, 2, rate, 0, "NONE", "not compressed"))
        wav.writeframes(samples.tobytes())
    run(ffmpeg, "-v", "error", "-i", "signal.wav", "soundtrack.flac")

    for width, height in ((1920, 1080), (1080, 1920)):
        args = ("--size", str(width), str(height), "--fps", "30")
        output = root / f"title-{width}.mkv"
        report = edit("render", "--show", fixture, *args, "--duration", "13", "--preset", "reference", "-o", output)
        assert report["frames"] == 390 and report["samples"] == 624000
        probe = json.loads(run(ffprobe, "-v", "error", "-count_frames", "-show_streams",
                               "-show_format", "-of", "json", output))
        video, audio = probe["streams"]
        assert video["r_frame_rate"] == "30/1"
        assert abs(float(probe["format"]["duration"]) - 13) <= 0.001
        assert (video["codec_name"], video["width"], video["height"], video["nb_read_frames"]) == (
            "ffv1", width, height, "390")
        assert audio["codec_name"] == "pcm_f32le" and audio["sample_rate"] == str(rate)
        assert_pcm(output)

        expected = root / "rehearsal.rgb"
        run(rehearsal, fixture, str(width), str(height), expected, env=live)
        frame_size = width * height * 3
        decoded = rgb_frames(output)
        assert len(decoded) == 4 * frame_size
        assert not any(decoded[:frame_size]), "opening frame must be blank"
        for index in range(1, 4):
            assert any(decoded[index * frame_size:(index + 1) * frame_size]), "title is missing"
        pixels = [decoded[i * frame_size:(i + 1) * frame_size] for i in range(1, 4)]
        assert len(set(pixels)) == 3, "kick, clap and settled pictures must differ"
        assert decoded == expected.read_bytes(), "decoded RGB differs from the live compositor"

    capabilities = edit("capabilities")["delivery"]
    listed = edit("render", "--preset", "list")
    assert listed["ok"] and listed["defaults"] == {
        "show": capabilities["show_render"]["preset"], "project": "reference",
    }
    names = {"h264", "reference", "ffv1-flac", "webm-quality", "webm-sdr"}
    assert listed["presets"] == {name: capabilities[name] for name in names}
    assert edit("render", "--show", "missing.js", "--preset", "list") == listed
    assert edit("render", "--show", "--preset", "list") == listed
    assert edit("validate", "missing.yaml", "--preset", "list") == listed
    assert edit("validate", "--preset", "list") == listed
    assert b"presets:" in run(freej, "edit", "render", "--preset", "list", env=headless)
    default = "ffv1-flac" if capabilities["ffv1-flac"]["available"] else "reference"
    assert capabilities["show_render"]["preset"] == default
    small = ("render", "--show", fixture, "--size", "320", "180", "--fps", "30",
             "--duration", "13")
    for preset in ("webm-quality", "webm-sdr"):
        if not capabilities[preset]["available"]:
            continue
        assert preset in capabilities["show_render"]["presets"]
        filename = f"{preset}.webm"
        report = edit(*small, "--preset", preset, "-o", filename)
        assert (report["preset"], report["container"], report["video_codec"], report["audio_codec"]) == (
            preset, "webm", "vp9", "opus")
        streams = json.loads(run(ffprobe, "-v", "error", "-show_streams", "-of", "json", filename))["streams"]
        assert [stream["codec_name"] for stream in streams] == ["vp9", "opus"]
        assert report["frames"] == 390 and len(decoded_pcm(filename)) == 13 * rate

    if default == "ffv1-flac":
        reference = root / "small-reference.mkv"
        compressed = root / "small-flac.mkv"
        edit(*small, "--preset", "reference", "-o", reference)
        report = edit(*small, "-o", compressed)
        assert (report["preset"], report["video_codec"], report["audio_codec"]) == ("ffv1-flac", "ffv1", "flac")
        assert compressed.stat().st_size < reference.stat().st_size
        assert rgb_frames(compressed) == rgb_frames(reference)
        audio = json.loads(run(ffprobe, "-v", "error", "-select_streams", "a", "-show_streams",
                               "-of", "json", compressed))["streams"][0]
        assert audio["codec_name"] == "flac" and audio["bits_per_raw_sample"] == "24"
        flac = assert_pcm(compressed, quantized=True)
        floating = assert_pcm(reference)
        scale = 2 ** 23
        for stored, sample in zip(flac, floating, strict=True):
            expected = min(scale - 1, int(sample * scale + (0.5 if sample >= 0 else -0.5))) / scale
            assert stored == expected, (stored, sample, expected)

    legacy = root / "legacy.js"
    legacy.write_text("""
        echo("legacy frame loop");
        let layer = new GeometryLayer(16, 16);
        add_layer(layer); layer.start();
        for (;;) {
            layer.draw(g => g.clear(show_time().frame === 0 ? 0x000000ff : 0xfe682eff));
            run(0);
        }
    """)
    report = edit("render", "--show", legacy, "--size", "32", "16", "--fps", "30000/1001",
                  "--duration", "1001/10000", "-o", "legacy.mkv")
    assert report["frames"] == 3
    frame = edit("frame", "--show", legacy, "--size", "32", "16", "--fps", "30000/1001",
                 "--frame", "2", "-o", "legacy.rgba")
    assert frame["time"] == {"num": 1001, "den": 15000}
    assert (root / "legacy.rgba").stat().st_size == 32 * 16 * 4

    def preview_colors(*args, filename, frames):
        report = edit("preview", *args, "--frames", ",".join(map(str, frames)), "-o", filename)
        assert report["frames"] == frames and report["command"] == "preview"
        pixels = run(ffmpeg, "-v", "error", "-i", filename, "-f", "rawvideo", "-pix_fmt", "rgb24", "-")
        assert len(pixels) == report["width"] * report["height"] * 3
        # The 32x16 canvas is centered in each 80px column with a 4px gutter.
        return [tuple(pixels[offset:offset+3]) for offset in
                ((8 * report["width"] + i * 84 + 32) * 3 for i in range(len(frames)))]

    show_args = ("--show", legacy, "--size", "32", "16", "--fps", "30000/1001")
    assert preview_colors(*show_args, filename="loop.png", frames=[0, 2]) == [(0, 0, 0), (254, 104, 46)]
    original = (root / "loop.png").read_bytes()
    edit("preview", *show_args, "--frames", "0", "-o", "loop.png", ok=False)
    assert (root / "loop.png").read_bytes() == original
    for invalid in ("", "-1", "1,", ",1", "0,,3", "2,2", "4,1", "3.2", "10000000",
                    ",".join(map(str, range(17)))):
        error = edit("preview", *show_args, "--frames", invalid, "-o", "invalid.png", ok=False)
        assert error["error"]["field"] == "/frames", error
    assert not (root / "invalid.png").exists()

    def time(num, den=1):
        return {"num": num, "den": den}

    script = root / "placed.js"
    script.write_text("""
        const layer = new GeometryLayer(16, 16);
        add_layer(layer);
        on_show_frame(() => {
            layer.start();
            layer.draw(g => g.clear(show_time().frame === 2 ? 0xff0000ff : 0x0000ffff));
        });
    """)
    project = {
        "format": "freej-edit", "version": 2, "id": "shows", "revision": 1,
        "canvas": {"width": 32, "height": 16}, "cadence": time(30),
        "audio": {"sample_rate": rate, "channels": 1},
        "assets": [{"id": "title", "kind": "show", "width": 32, "height": 16, "path": script.name}],
        "tracks": [{"id": "picture", "kind": "video"}],
        "clips": [{"id": "placed", "asset": "title", "track": "picture", "stream": 0, "at": time(1),
                   "range": {"unit": "time", "start": time(2, 30), "end": time(5, 30)},
                   "fade_in": time(0), "fade_out": time(0),
                   "transform": {"fit": "fit", "rotation": 0, "crop": None}}],
    }
    # JSON object syntax is also accepted by the YAML sequence reader.
    (root / "sequence.yaml").write_text(json.dumps(project))
    denied = edit("render", "sequence.yaml", "-o", "denied.mkv", ok=False)
    assert denied["error"]["code"] == "authorization_required", denied
    assert not (root / "denied.mkv").exists()
    edit("frame", "sequence.yaml", "--frame", "30", "--alpha", "straight", "--allow-scripts", "-o", "placed.rgba")
    assert (root / "placed.rgba").read_bytes()[:4] == b"\xff\0\0\xff"
    denied = edit("preview", "sequence.yaml", "--frames", "30,32", "-o", "denied.png", ok=False)
    assert denied["error"]["code"] == "authorization_required", denied
    assert not (root / "denied.png").exists()
    assert preview_colors("sequence.yaml", "--allow-scripts", filename="placed.png",
                          frames=[29, 30, 32]) == [(0, 0, 0), (255, 0, 0), (0, 0, 255)]
    for extra in (("--frames", "33"), ("--frames", "30", "--around", "placed"),
                  ("--frames", "30", "--screen"), ("--frames", "30", "--frames", "32")):
        edit("preview", "sequence.yaml", "--allow-scripts", *extra, "-o", "invalid.png", ok=False)
    assert not (root / "invalid.png").exists()
    short_edit = edit("preview", "sequence.yaml", "--allow-scripts", "-o", "preview.mkv")
    assert short_edit["frames"] == 33
    screen_log = root / "screen.log"
    with screen_log.open("wb") as stream, subprocess.Popen(
            [freej, "edit", "preview", "sequence.yaml", "--screen", "--start", "00:00:01", "--pause-at", "00:00:01",
             "--allow-scripts", "--timings"], cwd=root, env=live, stdout=stream, stderr=stream) as child:
        try:
            deadline = monotonic() + 10
            while b"first_picture_ms=" not in screen_log.read_bytes():
                assert child.poll() is None and monotonic() < deadline, screen_log.read_text()
                sleep(0.02)
            child.send_signal(signal.SIGINT)
            assert child.wait(timeout=5) in (0, 130), screen_log.read_text()
        finally:
            if child.poll() is None:
                child.kill()
                child.wait()
    project["assets"].append({"id": "music", "path": "soundtrack.flac"})
    project["tracks"].append({"id": "score", "kind": "audio"})
    project["clips"].append({
        "id": "sound", "asset": "music", "track": "score", "stream": 0, "at": time(0),
        "range": {"unit": "time", "start": time(0), "end": time(51, 4)},
        "fade_in": time(0), "fade_out": time(47, 20), "transform": None,
    })
    # Two show occurrences overlap on the same timeline and evaluate at
    # their own local in-points. The project still owns its soundtrack.
    other = {**project["clips"][0], "id": "other", "at": time(31, 30),
             "range": {"unit": "time", "start": time(0), "end": time(3, 30)}}
    project["clips"].append(other)
    project["duration"] = time(13)
    (root / "sequence.yaml").write_text(json.dumps(project))
    assert edit("render", "sequence.yaml", "--allow-scripts", "-o", "sequence.mkv")["frames"] == 390
    assert_pcm("sequence.mkv")
    assert edit("verify", "sequence.yaml", "sequence.mkv", "--allow-scripts")["ok"]
    if default == "ffv1-flac":
        assert edit("render", "sequence.yaml", "--allow-scripts", "--preset", "ffv1-flac",
                    "-o", "sequence-flac.mkv")["frames"] == 390
        assert_pcm("sequence-flac.mkv", quantized=True)
        assert edit("verify", "sequence.yaml", "sequence-flac.mkv", "--allow-scripts")["ok"]
        project["audio"]["master_gain"] = 16
        (root / "clipping.yaml").write_text(json.dumps(project))
        destination = root / "sequence-flac.mkv"
        published = destination.read_bytes()
        clipped = edit("render", "clipping.yaml", "--allow-scripts", "--preset", "ffv1-flac",
                       "-o", destination, ok=False)
        assert clipped["error"]["field"] == "/audio", clipped
        assert destination.read_bytes() == published

    bad = root / "bad.js"
    bad.write_text('run(0); throw Error("fixture failed after one submitted frame");')
    previous = (root / "legacy.mkv").read_bytes()
    error = edit("render", "--show", bad, "--size", "32", "16", "--fps", "30",
                 "--duration", "1", "-o", "legacy.mkv", ok=False)
    assert error["error"]["code"] == "script_error", error
    assert (root / "legacy.mkv").read_bytes() == previous
