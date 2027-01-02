"""Exercise override and packaged frei0r selection through the Windows CLI."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


def main():
    parser = argparse.ArgumentParser(__doc__)
    for name in ("freej", "ffmpeg", "filter", "source", "failure", "scratch"):
        parser.add_argument("--" + name, type=Path, required=True)
    args = parser.parse_args()
    args.scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="FreeJ DLLs ", dir=args.scratch.resolve()) as directory:
        work = Path(directory)
        first = work / "優先 DLLs"
        first.mkdir()
        grouped = work / "release layout"
        for group in ("filter", "generator"):
            (grouped / group).mkdir(parents=True)
        shutil.copyfile(args.filter, grouped / "filter" / "brightness.DLL")
        shutil.copyfile(args.source, grouped / "generator" / "color.dll")
        # A wrong kind in an earlier root must not shadow a later filter.
        shutil.copyfile(args.source, first / "brightness.dll")
        shutil.copyfile(args.failure, first / "test_init_failure.dll")
        (first / "invalid.dll").write_bytes(b"not a PE file")
        (first / "invert0r.dll").write_bytes(b"invalid override of a packaged effect")
        shutil.copyfile(args.filter, work / "stray.dll")
        env = dict(os.environ, FREI0R_PATH=f"{first};{grouped}", SDL_VIDEO_DRIVER="invalid-headless-driver")

        def run(*command, code=0, **extra_env):
            result = subprocess.run(command, cwd=work, env=dict(env, **extra_env), capture_output=True, timeout=15)
            assert result.returncode == code, (command, result.returncode, result.stderr)
            return result

        entries = [line.split("\t") for line in run(args.freej, "--frei0r-info").stdout.decode("utf-8").splitlines()]
        assert [row[1] for row in entries if row[0] == "dll:brightness"] == ["generator", "filter", "filter"]
        assert any(row[:2] == ["dll:color", "generator"] for row in entries)
        assert any(row[:2] == ["dll:test_init_failure", "unavailable"] and "init returned failure" in row[3]
                   for row in entries)
        assert any(row[:2] == ["dll:invalid", "unavailable"] and "Windows error 193" in row[3] for row in entries)
        assert all(row[0] != "dll:stray" for row in entries)

        def render(name, source, effect="", **expect):
            show = work / (name + ".js")
            movie = work / (name + ".mkv")
            setup = f'var layer = new GeneratorLayer(16, 16, "{source}");'
            if effect:
                setup += f'layer.add_filter(new Filter("{effect}"));'
            show.write_text(setup + "add_layer(layer); layer.start(); run(); quit();", encoding="utf-8")
            return run(args.freej, "edit", "render", "--show", show.name, "--size", "16", "16",
                       "--fps", "1", "--duration", "1", "-o", movie.name, **expect)

        def check(name, effect, expected, **extra_env):
            render(name, "dll:color", effect, **extra_env)
            pixels = run(args.ffmpeg, "-v", "error", "-i", name + ".mkv", "-f", "rawvideo", "-pix_fmt", "rgba", "-").stdout
            assert pixels == bytes(expected) * 256, (name, pixels[:4], expected)

        check("generator", "", (217, 83, 49, 255))
        check("mixed-case", "DlL:BrIgHtNeSs", (31, 217, 49, 255))
        check("dll", "dll:brightness", (31, 217, 49, 255))
        check("bare", "brightness", (31, 217, 49, 255))
        check("bundled", "builtin:brightness", (217, 83, 49, 255))
        check("reordered", "brightness", (31, 217, 49, 255), FREI0R_PATH=f"{grouped};{first}")
        assert b"Windows error 193" in render("bad", "dll:color", "dll:invalid", code=1).stderr
        assert b"expected frei0r filter, found generator" in render("kind", "dll:color", "dll:color", code=1).stderr
        assert b"not found in FREI0R_PATH" in render("absent", "dll:color", "dll:stray", code=1).stderr
        # A broken external override still allows the packaged registration by bare ID.
        render("fallback", "dll:color", "invert0r")
        render("offline", "builtin:test_pat_B", "brightness", FREI0R_PATH="")


if __name__ == "__main__":
    main()
