# SPDX-License-Identifier: GPL-3.0-or-later
import argparse
import errno
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


def run(exe, root, *args, ok=True, evaluated=False):
    env = dict(os.environ, SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy",
               SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    result = subprocess.run([exe, *args], cwd=root, env=env, text=True,
                            capture_output=True, timeout=20)
    assert result.returncode in ((0,) if ok else (1, 2)), (args, result.returncode, result.stdout, result.stderr)
    assert ("REQUEST_EVALUATED" in (result.stdout + result.stderr)) == evaluated, (
        args, result.stdout, result.stderr)
    assert not list(root.glob("*.freej-part")), args
    return result


def timestamps(ffprobe, path):
    output = subprocess.check_output(
        [ffprobe, "-v", "error", "-select_streams", "v:0", "-show_entries",
         "frame=pts_time", "-of", "csv=p=0", str(path)], text=True, timeout=10)
    return list(map(float, output.split()))


def direct(exe, root, ffprobe, native):
    args = ["edit", "render", "--show", "request.js", "--size", "16", "16",
            "--fps", "30000/1001", "--duration", "3003/30000", "--preset", "reference",
            "-o", "result.mkv"]
    for option, value in (("--size", "0"), ("--size", "2147483648"), ("--fps", "30000/0"),
                          ("--fps", "241"), ("--duration", "0"), ("-o", "absent/result.mkv")):
        invalid = args.copy()
        invalid[invalid.index(option) + 1] = value
        run(exe, root, *invalid, ok=False)
        assert not (root / "result.mkv").exists()
    run(exe, root, *args, "--size", "16", "16", ok=False)
    run(exe, root, *args, "--duration", "3003/30000", ok=False)
    run(exe, root, *args, "-o", "other.mkv", ok=False)
    assert not (root / "other.mkv").exists()
    if sys.platform.startswith("linux"):
        # Both Linux binaries use the fixture directory's real component limit.
        extension = ".mkv"
        limit = os.pathconf(root, "PC_NAME_MAX")
        assert limit > len(extension), limit
        name = "x" * (limit + 1 - len(extension)) + extension
        try:
            (root / name).lstat()
        except OSError as error:
            assert error.errno == errno.ENAMETOOLONG, error
        else:
            raise AssertionError("fixture did not exceed the filesystem component limit")
        before = set(root.iterdir())
        options = ["--json"] if native else []
        result = run(exe, root, *args[:-1], name, *options, ok=False)
        if native:
            error = json.loads(result.stdout)["error"]
            assert error["code"] == "output_error" and error["field"] == "/output", error
            assert "inspect output destination" in error["message"], error
        else:
            assert "inspect show output" in result.stderr, result.stderr
        assert set(root.iterdir()) == before, "invalid destination left partial output"
    run(exe, root, *args, evaluated=True)
    return timestamps(ffprobe, root / "result.mkv")


def decimal_rate(exe, root, ffprobe):
    (root / "decimal.js").write_text("""
        echo("REQUEST_EVALUATED");
        on_show_frame(() => {
            const t = show_time();
            echo("CADENCE " + [t.frame, t.num, t.den].join(","));
        });
    """, encoding="utf-8")
    for cadence, duration, output in (("29.97", "0.1", "decimal.mkv"),
                                      ("2997/100", "1/10", "rational.mkv")):
        result = run(exe, root, "edit", "render", "--show", "decimal.js", "--size", "16", "16",
                     "--fps", cadence, "--duration", duration, "-o", output, evaluated=True)
        clock = [line for line in (result.stdout + result.stderr).splitlines()
                 if line.startswith("CADENCE ")]
        assert clock == ["CADENCE 0,0,2997", "CADENCE 1,100,2997", "CADENCE 2,200,2997"], clock
        assert timestamps(ffprobe, root / output) == [0, 0.033, 0.067]


def project(exe, root):
    def time(num, den=1):
        return {"num": num, "den": den}

    doc = {
        "format": "freej-edit", "version": 2, "id": "request", "revision": 1,
        "canvas": {"width": 16, "height": 16}, "cadence": time(30000, 1001),
        "audio": {"sample_rate": 48000, "channels": 1},
        "assets": [{"id": "ink", "kind": "show", "width": 16, "height": 16, "path": "request.js"}],
        "tracks": [{"id": "picture", "kind": "video"}],
        "clips": [{"id": "clip", "asset": "ink", "track": "picture", "stream": 0, "at": time(0),
                   "range": {"unit": "time", "start": time(0), "end": time(3003, 30000)},
                   "fade_in": time(0), "fade_out": time(0),
                   "transform": {"fit": "fit", "rotation": 0, "crop": None}}],
    }
    (root / "project.json").write_text(json.dumps(doc), encoding="utf-8")
    args = ["edit", "render", "project.json", "--json", "--preset", "reference", "-o", "project.mkv"]
    denied = run(exe, root, *args, ok=False)
    diagnostics = denied.stdout + denied.stderr
    assert "authorization_required" in diagnostics, diagnostics
    assert not (root / "project.mkv").exists()
    run(exe, root, *args, "--allow-scripts", "--allow-scripts", ok=False)
    run(exe, root, *args, "--allow-scripts", evaluated=True)
    assert (root / "project.mkv").is_file()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--native")
    parser.add_argument("--windows", required=True)
    parser.add_argument("--portable", action="store_true")
    parser.add_argument("--ffprobe", default="ffprobe")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="freej-show-requests-", dir=Path.cwd()) as directory:
        root = Path(directory)
        for platform, exe in (("native", args.native), ("windows", args.windows)):
            if not exe:
                continue
            exe = str(Path(exe).resolve())
            work = root / platform
            work.mkdir()
            (work / "request.js").write_text("""
                echo("REQUEST_EVALUATED");
                let next = 0;
                on_show_frame(() => {
                    const t = show_time();
                    if (t.frame !== next++ || t.num !== t.frame * 1001 || t.den !== 30000)
                        throw Error("request cadence or client state changed");
                });
            """, encoding="utf-8")
            stamps = direct(exe, work, args.ffprobe, platform == "native")
            assert stamps == [0, 0.033, 0.067], (platform, stamps)
            if platform == "windows":
                decimal_rate(exe, work, args.ffprobe)
            if platform == "native" or not args.portable:
                project(exe, work)
            if platform == "windows" and args.portable:
                run(exe, work, "--request-clients", "request.js", evaluated=True)


if __name__ == "__main__":
    main()
