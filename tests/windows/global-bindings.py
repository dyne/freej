# SPDX-License-Identifier: GPL-3.0-or-later
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile


LIVE = """
function outcome(call) {
    try { return String(call()); } catch (error) { return error.message; }
}
const layer = new VectorLayer(16, 20);
const results = {
    dimensions: [get_width(), get_height()],
    attach: add_layer(layer),
    missingLayer: outcome(() => add_layer()),
    clear: String(set_clear_all()),
    unclear: String(unset_clear_all()),
    rate25: String(set_fps(25)),
    den25: show_time().den,
    rateFractional: String(set_fps(29.97)),
    runMissing: outcome(() => run()),
    numFractional: show_time().num,
    denFractional: show_time().den,
    rateMissing: outcome(() => set_fps()),
    rateExtra: outcome(() => set_fps(25, 1)),
    rateString: outcome(() => set_fps("25")),
    rateNonfinite: outcome(() => set_fps(Infinity)),
    rateZero: outcome(() => set_fps(0)),
    rateHigh: outcome(() => set_fps(241)),
    rateOverflow: outcome(() => set_fps(2147483648)),
    runString: outcome(() => run("0")),
    runZero: outcome(() => cafudda(0)),
    runNegative: outcome(() => run(-1)),
    echoMissing: outcome(() => echo()),
};
results.frame = show_time().frame;
let coerced = 0;
results.echoObject = outcome(() => echo({toString() {
    ++coerced;
    set_fps(25);
    return "NESTED_ECHO";
}}));
results.coerced = coerced;
echo("GLOBALS " + JSON.stringify(results));

on_show_frame(() => {
    const nested = outcome(() => run(0));
    const nestedInvalid = outcome(() => cafudda("bad"));
    echo("STOP " + JSON.stringify([show_time().frame, nested, nestedInvalid]));
    quit();
});
"""

INDEXED = """
const layer = new VectorLayer(16, 20);
layer.draw(g => g.clear(0xffffffff));
add_layer(layer);
layer.start();
set_fps(29.97);
const returned = String(run(0.1));
echo("DURATION " + JSON.stringify([show_time().frame, show_time().den, returned]));
while (!show_time().finished) run();
quit();
"""


def record(output, prefix):
    rows = [line[len(prefix):] for line in output.splitlines() if line.startswith(prefix)]
    assert len(rows) == 1, (prefix, output)
    return json.loads(rows[0])


def check(exe, scratch, windows):
    env = dict(os.environ, HOME=str(scratch), SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy",
               SDL_VIDEODRIVER="dummy", SDL_AUDIODRIVER="dummy")
    (scratch / "live.js").write_text(LIVE, encoding="utf-8")
    (scratch / "indexed.js").write_text(INDEXED, encoding="utf-8")

    def run(args, expected):
        result = subprocess.run([exe, *args], cwd=scratch, env=env,
                                capture_output=True, text=True, timeout=15)
        assert result.returncode == expected, (exe, args, result.stdout, result.stderr)
        return result.stdout + "\n" + result.stderr

    size = [] if windows else ["-s", "16x20"]
    output = run([*size, "-j", "live.js"], 0 if windows else 1)
    actual = record(output, "GLOBALS ")
    bounds = "show frame rate must be in [1, 240]"
    arity = "in function 'operator()': 'set_fps requires one frame rate'"
    invalid_type = "argument is not a number"
    expected = {
        "dimensions": [16, 20],
        "attach": True,
        "missingLayer": "add_layer requires a Layer" if windows else "ctx_add_layer requires at least 1 arguments",
        "clear": "undefined",
        "unclear": "undefined",
        "rate25": "undefined",
        "den25": 25,
        "rateFractional": "undefined",
        "numFractional": 100 if windows else 1,
        "denFractional": 2997 if windows else 30,
        "rateMissing": arity if windows else "set_fps requires a rate",
        "rateExtra": arity if windows else "undefined",
        "rateString": invalid_type,
        "rateNonfinite": "argument must be a finite number",
        "rateZero": bounds if windows else "set_fps requires a positive rate",
        "rateHigh": bounds if windows else "undefined",
        "rateOverflow": bounds if windows else "number is outside the integer range",
        "runString": invalid_type,
        "runMissing": "undefined",
        "runZero": "undefined",
        "runNegative": "Windows run duration must be nonnegative" if windows else "undefined",
        "echoMissing": "undefined" if windows else "freej_echo requires at least 1 arguments",
        "frame": 2 if windows else 3,
        "echoObject": "undefined" if windows else "argument is not a string",
        "coerced": 1 if windows else 0,
    }
    assert actual == expected, (exe, {name: (actual.get(name), value) for name, value in expected.items()
                                       if actual.get(name) != value}, actual.keys() - expected.keys())
    assert output.splitlines().count("NESTED_ECHO") == int(windows), output
    callback = "let FreeJ advance the on_show_frame callback"
    if not windows:
        callback = f"in function 'cafudda': '{callback}'"
    assert record(output, "STOP ") == [
        expected["frame"], callback, callback if windows else invalid_type
    ], output

    output = run(["edit", "render", "--show", "indexed.js", "--size", "16", "20",
                  "--fps", "25", "--duration", "5/25", "-o", "indexed.mkv"], 0)
    assert record(output, "DURATION ") == [3 if windows else 1, 25, "undefined"], output
    assert (scratch / "indexed.mkv").stat().st_size > 0


with tempfile.TemporaryDirectory() as temp:
    for flavor, exe in zip(("linux", "windows"), sys.argv[1:], strict=True):
        work = Path(temp) / flavor
        work.mkdir()
        check(str(Path(exe).resolve()), work, flavor == "windows")
        print(f"PASS {flavor} global bindings and clocks")
