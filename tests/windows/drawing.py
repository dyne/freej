"""Portable Windows drawing correctness and actual Cairo operation counts.

This uses the real Windows sources on Linux, without Win32/display qualification
or elapsed-time assertions. The wrapped driver counts 13 x 11 fixture surfaces.
"""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

PRELUDE = '''
var a = new VectorLayer(13,11), b = new VectorLayer(13,11), saved;
a.clear(0x314159ff); b.clear(0x314159ff);
function assert(ok) { if (!ok) throw Error("drawing assertion"); }
function rejects(fn, expected) {
    var caught = false;
    try { fn(); } catch (e) { caught = true; if (expected) assert(e === expected); }
    assert(caught);
}
function bytes(layer, mode) { return Array.from(layer.rgba(mode).pixels); }
function equal(x,y) {
    for (var mode of ["straight","premultiplied"])
        assert(bytes(x,mode).join() === bytes(y,mode).join());
}
function paired(fn) { a.draw(fn); fn(b); equal(a,b); }
var original = bytes(a,"premultiplied").join();
function unchanged() { assert(bytes(a,"premultiplied").join() === original); }
'''

# copies and scratch allocations are observed Cairo calls, not estimates.
# Every case starts with two published surfaces; reference b draws immediately.
CASES = [
    ("clear-first", 'paired(g=>g.clear(0));', 0, 1, 0),
    ("translucent-clear", '''paired(g=>g.clear(0x7137e57f));
        var p=bytes(a,"premultiplied");
        for(var i=0;i<p.length;i+=4) assert(p.slice(i,i+4).join()==="56,27,114,127");''', 0, 1, 0),
    ("inherited-transform-clear", '''a.translate(3,2); b.translate(3,2);
        paired(g=>{g.clear(0x99775580);g.color(0x00ff00ff);g.fillRect(0,0,2,2);});''', 0, 1, 0),
    ("overlay", 'paired(g=>{g.color(0x00ff007f);g.fillRect(2,3,4,5);});', 1, 1, 0),
    ("path-before-clear", '''paired(g=>{g.beginPath();g.rect(1,2,4,5);
        g.clear(0x1122337f);g.color(0xff0000ff);g.fill();});''', 1, 1, 0),
    ("save-restore", '''paired(g=>{g.save();g.translate(2,1);g.clear(0);
        g.color(0xffffffff);g.fillRect(0,0,2,2);g.restore();g.fillRect(9,8,2,2);});''', 1, 1, 0),
    ("clip-before-clear", '''paired(g=>{g.beginPath();g.rect(2,3,4,5);g.clip();
        g.clear(0x9966337f);g.color(0xffffffff);g.fillRect(0,0,13,11);});''', 1, 1, 0),
    ("inherited-saved-clip", '''a.save();a.translate(2,1);a.beginPath();a.rect(0,0,1,1);a.clip();
        a.draw(g=>{g.clear(0x9966337f);g.color(0xffffffff);g.fillRect(0,0,2,2);});
        b.translate(2,1);b.clear(0x9966337f);b.color(0xffffffff);b.fillRect(0,0,2,2);equal(a,b);''', 0, 1, 0),
    ("empty", '''a.color(0xff0000ff);a.translate(3,2);a.draw(g=>{});unchanged();
        a.fillRect(0,0,1,1);b.color(0x000000ff);b.fillRect(0,0,1,1);equal(a,b);''', 0, 0, 0),
    ("path-handle-only", '''a.draw(g=>{saved=g.path().moveTo(0,0).lineTo(2,2);});
        unchanged();assert(saved!==undefined);''', 0, 0, 0),
    ("retained-target", '''a.draw(g=>{saved=g;g.clear(0x314159ff);});
        rejects(()=>saved.clear(0));unchanged();''', 0, 1, 0),
    ("throw-before-use", '''var reason={};rejects(()=>a.draw(g=>{saved=g;throw reason;}),reason);
        rejects(()=>saved.clear(0));unchanged();''', 0, 0, 0),
    ("throw-after-clear", '''var reason={};rejects(()=>a.draw(g=>{saved=g;g.clear(0);throw reason;}),reason);
        rejects(()=>saved.clear(0));unchanged();''', 0, 1, 0),
    ("throw-after-overlay", '''var reason={};rejects(()=>a.draw(g=>{g.fillRect(0,0,13,11);throw reason;}),reason);
        unchanged();''', 1, 1, 0),
    ("caught-invalid", '''rejects(()=>a.draw(g=>{g.clear(0);rejects(()=>g.restore());}));unchanged();''', 0, 1, 0),
    ("unbalanced-state", 'rejects(()=>a.draw(g=>{g.save();g.clear(0);}));unchanged();', 1, 1, 0),
    ("incomplete-gradient", '''rejects(()=>a.draw(g=>{g.clear(0);g.beginLinearGradient(0,0,13,11);}));
        unchanged();''', 0, 1, 0),
    ("promise-return", 'rejects(()=>a.draw(g=>{g.clear(0);return Promise.resolve();}));unchanged();', 0, 1, 0),
    ("empty-promise", 'rejects(()=>a.draw(g=>Promise.resolve()));unchanged();', 0, 0, 0),
    ("nested-same", 'rejects(()=>a.draw(g=>{g.clear(0);a.draw(h=>h.clear(0));}));unchanged();', 0, 1, 0),
    ("nested-other", '''var c=new VectorLayer(7,5);
        a.draw(g=>{g.clear(0);c.draw(h=>h.clear(0xffffffff));g.color(0xff0000ff);g.fillRect(1,1,2,2);});
        b.clear(0);b.color(0xff0000ff);b.fillRect(1,1,2,2);equal(a,b);''', 0, 1, 0),
    ("nested-outer-target", '''var c=new VectorLayer(7,5);
        a.draw(g=>c.draw(h=>{g.clear(0);h.clear(0xffffffff);g.fillRect(1,1,2,2);}));
        b.clear(0);b.fillRect(1,1,2,2);equal(a,b);''', 0, 1, 0),
    ("nested-failure", '''var c=new VectorLayer(7,5),reason={};
        a.draw(g=>{g.clear(0);rejects(()=>c.draw(h=>{h.clear(0xffffffff);throw reason;}),reason);});
        b.clear(0);equal(a,b);assert(bytes(c,"straight").every(x=>x===0));''', 0, 1, 0),
    ("nested-unhandled-failure", '''var c=new VectorLayer(7,5),reason={};
        rejects(()=>a.draw(g=>{g.clear(0);c.draw(h=>{h.clear(0xffffffff);throw reason;});}),reason);
        unchanged();assert(bytes(c,"straight").every(x=>x===0));''', 0, 1, 0),
    ("snapshots", '''var snapshot=a.rgba("straight"),old=Array.from(snapshot.pixels).join();
        for(var i=0;i<4;i++){equal(a,b);a.draw(g=>{});}
        a.draw(g=>g.clear(0));assert(Array.from(snapshot.pixels).join()===old);
        b.clear(0);for(var i=0;i<4;i++)equal(a,b);''', 0, 1, 0),
    ("allocation-clear", '''rejects(()=>a.draw(g=>{saved=g;g.clear(0);}));unchanged();
        rejects(()=>saved.clear(0));a.draw(g=>g.clear(0x314159ff));unchanged();''', 0, 2, 1),
    ("allocation-overlay", '''rejects(()=>a.draw(g=>g.fillRect(0,0,13,11)));unchanged();
        a.draw(g=>g.clear(0x314159ff));unchanged();''', 0, 2, 1),
    ("caught-allocation", '''rejects(()=>a.draw(g=>{rejects(()=>g.clear(0));g.color(0xff0000ff);
        g.fillRect(0,0,13,11);}));unchanged();''', 1, 2, 1),
    ("allocation-cxx", '''rejects(()=>a.draw(g=>{saved=g;g.clear(0);}));unchanged();
        rejects(()=>saved.clear(0));a.draw(g=>g.clear(0x314159ff));unchanged();''', 0, 2, 1),
    ("geometry-current-source", '''var c=new GeometryLayer(13,11);c.clear(0x314159ff);
        c.color(0x00ff007f);c.draw(g=>g.clear());b.clear(0x00ff007f);equal(c,b);''', 1, 2, 0),
    ("publication", '''add_layer(a);a.start();run(0);
        a.draw(g=>{g.clear(0xff0000ff);run(0);});run(0);
        rejects(()=>a.draw(g=>{g.clear(0x00ff00ff);run(0);throw Error("abort");}));run(0);''', 0, 2, 0),
]


def main():
    binary, scratch = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
    scratch.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix="run-", dir=scratch))
    results = []
    for name, body, copies, extra_allocations, failures in CASES:
        here = root / name
        here.mkdir()
        script = here / "show.js"
        script.write_text(PRELUDE + body + '\necho("PIXELS " + bytes(a,"straight").join() + "|" + '
                          'bytes(a,"premultiplied").join());echo("PASS ' + name + '");quit();\n')
        counts = here / "counts.json"
        env = dict(os.environ, SDL_VIDEO_DRIVER="dummy", SDL_AUDIO_DRIVER="dummy",
                   FREEJ_DRAWING_COUNTS=str(counts), FREEJ_TEST_PACING_CLOCK="step")
        env.pop("FREEJ_DRAWING_FAIL_AT", None)
        env.pop("FREEJ_DRAWING_BAD_ALLOC", None)
        if failures:
            env["FREEJ_DRAWING_FAIL_AT"] = "3"
        if name == "allocation-cxx":
            env["FREEJ_DRAWING_BAD_ALLOC"] = "1"
        if name == "publication":
            env["FREEJ_SHOW_CAPTURE"] = str(here / "frames.rgba")
        command = [str(binary), "-j", str(script)]
        result = subprocess.run(command, cwd=here, env=env, capture_output=True, timeout=20)
        (here / "stdout.log").write_bytes(result.stdout)
        (here / "stderr.log").write_bytes(result.stderr)
        record = dict(case=name, command=command, exit=result.returncode, expected=dict(
            allocations=2 + extra_allocations, failed_allocations=failures,
            copies=copies, copy_bytes=copies * 13 * 11 * 4))
        if counts.exists():
            record["observed"] = json.loads(counts.read_text())
        results.append(record)
        (root / "results.json").write_text(json.dumps(results, indent=2) + "\n")
        assert result.returncode == 0, (name, "show failed", here / "stderr.log")
        lines = result.stdout.splitlines()
        assert len(lines) == 2 and lines[0].startswith(b"PIXELS ") and lines[1] == ("PASS " + name).encode(), (
            name, "missing assertion completion")
        record["final_snapshot_sha256"] = hashlib.sha256(lines[0]).hexdigest()
        assert record.get("observed") == record["expected"], (name, record)
        if name == "publication":
            raw = (here / "frames.rgba").read_bytes()
            assert len(raw) == 5 * 13 * 11 * 4, ("publication frame count", len(raw))
            frames = [raw[i:i+13*11*4] for i in range(0, len(raw), 13*11*4)]
            assert frames[0] == frames[1] and frames[0] != frames[2]
            assert frames[2] == frames[3] == frames[4], "unpublished or failed pixels escaped"
            record["frames_sha256"] = [hashlib.sha256(frame).hexdigest() for frame in frames]
        print("PASS", name, json.dumps(record["observed"], sort_keys=True), flush=True)
    (root / "results.json").write_text(json.dumps(results, indent=2) + "\n")
    print(json.dumps(dict(passed=len(results), failed=0, skipped=0, results=str(root / "results.json"))))


if __name__ == "__main__":
    main()
