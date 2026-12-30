"""Native fault matrix and an unchanged production CLI show on real Vulkan."""
import hashlib
import json
import os
from pathlib import Path
import select
import shutil
import struct
import subprocess
import sys
import zlib
import datetime

driver, destination, wm, cli = map(lambda value: Path(value).resolve(), sys.argv[1:5])
here = Path(__file__).resolve().parent
native = subprocess.run([sys.executable, here / "present.py", driver, destination, wm, "startup", "no-fault", "no-exception"],
                        capture_output=True, timeout=145)
destination.mkdir(parents=True, exist_ok=True)
(destination / "native.log").write_bytes(native.stdout + native.stderr)
if native.returncode:
    if native.returncode == 77 and not os.environ.get("FREEJ_GPU_TEST_ICD"):
        sys.exit(77)
    raise RuntimeError(native.stderr.decode())
native_run=Path(json.loads((destination/"latest.json").read_text())["path"])
startup=(native_run/"startup.log").read_text()
startup_trace=json.loads((native_run/"startup/trace.json").read_text())
startup_clocks=[json.loads(line[len("GPU_CLOCK "):])for line in startup.splitlines()if line.startswith("GPU_CLOCK ")]
if (len(startup_trace)!=1 or startup_trace[0]["case"]!="auto-startup" or
    len(startup_trace[0]["frames"])!=9 or len(startup_clocks)!=9 or
    any(row["frame"]!=n or row["calls"]!=n+1 for n,row in enumerate(startup_clocks)) or
    "transition=device-start-loader requested=auto frame=0"not in startup or
    "FALLBACK_STARTUP auto CPU playback and forced pre-playback error passed"not in startup or
    "used=vulkan stage=present"in startup):
    raise RuntimeError("qualified auto startup failure did not preserve CPU playback")
for row in startup_trace[0]["frames"]:
    if row["actual"]!=row["expected"] or row["reason"]!="cpu-device"or row["transitions"]!=2:
        raise RuntimeError("startup CPU pixels or bounded transition changed")
lines=(native_run/"normal.log").read_text().splitlines()
active=None
clocks={}
transitions={}
control=None
for line in lines:
    if line.startswith("FALLBACK_CASE "):
        active=line.split(" ",1)[1]
        clocks[active]=[]
        transitions[active]=[]
    elif line.startswith("GPU_CLOCK "):
        if active is None:
            raise RuntimeError("unscoped real show callback")
        clocks[active].append(json.loads(line[len("GPU_CLOCK "):]))
    elif line.startswith("FALLBACK_CASE_END "):
        active=None
    elif line.startswith("FALLBACK_CONTROL "):
        control=line.split(" ",1)[1]
    elif line.startswith("FALLBACK_CONTROL_END "):
        control=None
    elif "GPU live transition=" in line:
        if active is None and control is not None:
            continue
        if active is None:
            raise RuntimeError("unscoped fallback diagnostic")
        transitions[active].append(line.split("transition=",1)[1].split()[0])
for name,rows in clocks.items():
    count=5 if name.startswith("forced") or name=="auto-cpu-throw" else 9
    if len(rows)!=count or any(row["frame"]!=n or row["calls"]!=n+1 for n,row in enumerate(rows)):
        raise RuntimeError((name,"actual callback count/frame IDs changed"))
if len(clocks)!=24:
    raise RuntimeError("native fault cases missing")
paired=[]
prefix=[("gpu",1)]*2+[("unsupported-operation",2)]*2
expected_paths={
    "vulkan-mixed":prefix+[("gpu",3)]*5,
    "auto-allocation":[("gpu",1)]*2+[("target-allocation",2)]+[("cpu-device",3)]*6,
    "auto-submit":prefix+[("submission-aborted",3)]+[("cpu-device",4)]*4,
    "auto-present":prefix+[("present-failure",4)]+[("cpu-device",5)]*4,
    "auto-claim":[("cpu-device",2)]*9,
    "auto-loss":prefix+[("device-loss",3)]+[("cpu-device",4)]*4,
    "auto-loss-gpu":[("gpu",1)]*4+[("device-loss",2)]+[("cpu-device",3)]*4,
    "auto-present-loss":[("gpu",1)]*4+[("present-failure",2)]+[("cpu-device",3)]*4,
    "auto-readback":[("gpu",1)]*4+[("present-failure",2)]+[("cpu-device",3)]*4,
    "auto-picture":prefix+[("present-failure",3)]+[("cpu-device",4)]*4,
    "auto-mutable":prefix+[("device-cpu-upload",3)]*5,
    "vulkan-pressure":prefix+[("queue-full",3)]+[("gpu",4)]*4,
    "vulkan-budget":prefix+[("byte-budget",4)]+[("cpu-device",5)]*4,
    "forced-submit":prefix,"forced-present":prefix,
    "auto-encode":prefix+[("device-exception",3)]+[("cpu-device",4)]*4,
    "auto-present-throw":prefix+[("present-exception",4)]+[("cpu-device",5)]*4,
    "auto-snapshot-wait":[("gpu",1)]*4+[("snapshot-failure",2)]+[("cpu-device",3)]*4,
    "auto-snapshot-throw":[("gpu",1)]*4+[("snapshot-exception",2)]+[("cpu-device",3)]*4,
    "forced-encode":prefix,"forced-present-throw":prefix,
    "forced-snapshot-wait":[("gpu",1)]*4,"forced-snapshot-throw":[("gpu",1)]*4,
    "auto-cpu-throw":prefix,
}
if set(clocks)!=set(expected_paths):
    raise RuntimeError("fault matrix identity changed")
for case in json.loads((native_run/"normal/trace.json").read_text()):
    name=case["case"]
    if [(row["reason"],row["transitions"]) for row in case["frames"]]!=expected_paths[name]:
        raise RuntimeError((name,"fallback reason/transition path changed"))
    events=transitions[name]
    # Forced presentation fails after the fifth successful composition, which
    # legitimately reports its GPU transition before propagating the error.
    expected_events=expected_paths[name][-1][1]+(name in ("forced-present","forced-present-throw"))
    if len(events)!=expected_events or any(a==b for a,b in zip(events,events[1:])):
        raise RuntimeError((name,"diagnostics repeated or transition missing"))
    for row in case["frames"]:
        actual,expected=(bytes.fromhex(row[key]) for key in ("actual","expected"))
        if actual!=expected or len(actual)!=row["width"]*row["height"]*4:
            raise RuntimeError("retained frame comparison failed")
        paired.append(dict(case=case["case"],tick=row["tick"],width=row["width"],height=row["height"],
                           actualSHA256=hashlib.sha256(actual).hexdigest(),expectedSHA256=hashlib.sha256(expected).hexdigest()))
(native_run/"paired-digests.json").write_text(json.dumps(paired,indent=2)+"\n")
controls=json.loads((native_run/"normal/controls.json").read_text())
control_names={"encoder-present-loss","clear-present-loss","resize-present-loss","expose-wait","expose-throw",
               "expose-clear-throw","expose-clear-throw-unretained","expose-resize-throw","base-wait","base-throw",
               "forced-expose-throw","forced-base-throw"}
if len(controls)!=12 or {row["case"] for row in controls}!=control_names:
    raise RuntimeError("observation fault controls missing")
control_digests=[]
for row in controls:
    if row["case"].startswith("forced"):
        if not row.get("explicitError"):
            raise RuntimeError("forced observation silently failed")
    else:
        actual,expected=(bytes.fromhex(row[key]) for key in ("actual","expected"))
        if actual!=expected or len(actual)!=row["width"]*row["height"]*4:
            raise RuntimeError("retained observation comparison failed")
        control_digests.append(dict(case=row["case"],width=row["width"],height=row["height"],
                                   actualSHA256=hashlib.sha256(actual).hexdigest(),expectedSHA256=hashlib.sha256(expected).hexdigest()))
(native_run/"observation-digests.json").write_text(json.dumps(control_digests,indent=2)+"\n")
if "FALLBACK_SCRATCH isolated writable callback passed" not in "\n".join(lines):
    raise RuntimeError("writable callback control missing")
if "FALLBACK_CLAIM forced claim returned cleanly" not in "\n".join(lines):
    raise RuntimeError("forced claim control missing")
root = destination / ("cli-" + os.urandom(6).hex())
root.mkdir()
(root/"home").mkdir()
if len(sys.argv)>5:
    plugins=root/"home/.freej/plugins"
    plugins.mkdir(parents=True)
    shutil.copyfile(sys.argv[5],plugins/"brightness.so")
def png(path, width, height, seed):
    def chunk(name, value):
        return struct.pack(">I", len(value)) + name + value + struct.pack(">I", zlib.crc32(name + value))
    data = b"".join(b"\0" + bytes(v for x in range(width)
        for v in ((x*13+seed)&255, (y*19+seed*3)&255, (x+y+seed*7)&255, 255))
        for y in range(height))
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(data)) + chunk(b"IEND", b""))
png(root / "base.png", 32, 24, 17)
png(root / "overlay.png", 16, 16, 71)
source = here.parent / "show-replay"
for name in ("scene.js", "video.js"):
    shutil.copyfile(source / name, root / name)
    assert hashlib.sha256((source/name).read_bytes()).digest() == hashlib.sha256((root/name).read_bytes()).digest()
env = dict(os.environ, HOME=str(root/"home"), SDL_VIDEODRIVER="x11", SDL_AUDIODRIVER="dummy", MESA_SHADER_CACHE_DISABLE="true")
forced = env.get("FREEJ_GPU_TEST_ICD")
if forced:
    env.update(VK_DRIVER_FILES=forced, VK_ICD_FILENAMES=forced)
read_fd, write_fd = os.pipe()
with (root/"xvfb.log").open("w") as log:
    server = subprocess.Popen(["Xvfb", "-displayfd", str(write_fd), "-screen", "0", "800x600x24",
                               "-nolisten", "tcp", "-ac"], pass_fds=(write_fd,), stdout=log, stderr=log)
os.close(write_fd)
manager = None
records = []
try:
    if not select.select([read_fd], [], [], 10)[0]:
        raise RuntimeError("CLI Xvfb readiness")
    display = os.read(read_fd, 32).decode().strip()
    if not display.isdecimal():
        raise RuntimeError("CLI Xvfb display")
    env["DISPLAY"] = ":" + display
    manager = subprocess.Popen([wm], env=env, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if not select.select([manager.stdout], [], [], 10)[0] or manager.stdout.readline() != b"ready\n":
        raise RuntimeError("CLI window manager readiness")
    def run(name, mode, changes, expected, show, size="64x48"):
        current = dict(env, **changes)
        argv = [str(cli), "--gpu="+mode, "-D", "1", "-s", size, "-j", str(root/"video.js")]
        started=datetime.datetime.now(datetime.timezone.utc).isoformat()
        with (root/(name+".log")).open("wb") as log:
            result = subprocess.run(argv, cwd=root, env=current, stdout=log, stderr=subprocess.STDOUT, timeout=30)
        text = (root/(name+".log")).read_text(errors="replace")
        records.append(dict(case=name, argv=argv, exit=result.returncode, video=current.get("SDL_VIDEODRIVER"),
                            cwd=str(root),observedAt=started,completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),
                            logSHA256=hashlib.sha256((root/(name+".log")).read_bytes()).hexdigest()))
        if result.returncode != expected:
            raise RuntimeError((name, result.returncode, text[-1500:]))
        if show:
            for cue in ("loaded", "parameter", "hidden", "shown", "reordered", "reloaded"):
                if "replay: cue "+cue+" " not in text:
                    raise RuntimeError((name, "missing actual script cue", cue))
            if "replay: quit" not in text or any(word in text for word in
                    ("Live show:", "forced device failure", "forced present failure", "unfreezable CPU", "SCRIPT_ERROR")):
                raise RuntimeError((name, "show did not complete successfully", text[-1000:]))
        elif "replay: cue " in text or "used=vulkan stage=present" in text:
            raise RuntimeError((name, "unavailable live backend entered playback"))
        return text
    run("cpu", "off", {}, 1, True)
    gpu = run("vulkan", "vulkan", {}, 1, True)
    if "used=vulkan stage=present" not in gpu:
        raise RuntimeError("production show has no real Vulkan presentation")
    import re
    summaries = re.findall(r"GPU live closed frames=(\d+) presents=(\d+) draws=(\d+) cpu_frames=(\d+)", gpu)
    if not summaries or not any(int(f)>=48 and int(p)>0 and int(d)>0 for f,p,d,c in summaries):
        raise RuntimeError("production show has no actual live source draws and frame completion")
    # Keep the show unchanged while increasing actual canvas work. This covers
    # sustained production admission/upload pressure independently of injection.
    stress=run("vulkan-pressure", "vulkan", {}, 1, True, "3840x2160")
    summaries=re.findall(r"GPU live closed frames=(\d+) presents=(\d+) draws=(\d+) cpu_frames=(\d+)",stress)
    if not summaries or not any(int(f)==48 and int(p)==48 and int(d)>0 for f,p,d,c in summaries):
        raise RuntimeError("production pressure show lost a committed frame")
    for name, video in (("headless-first", "offscreen,x11"), ("headless-fallback", "absent,offscreen")):
        output = run(name, "vulkan", {"SDL_VIDEODRIVER": video}, 2, False)
        if "video=offscreen" not in output:
            raise RuntimeError("actual SDL driver list selection was not reported")
    output = run("auto-headless", "auto", {"SDL_VIDEODRIVER": "offscreen,x11"}, 1, True)
    if "used=vulkan stage=present" in output:
        raise RuntimeError("unqualified headless auto enabled GPU")
    run("missing-icd", "vulkan", {"VK_DRIVER_FILES": str(root/"absent.json"),
                                  "VK_ICD_FILENAMES": str(root/"absent.json")}, 2, False)
finally:
    os.close(read_fd)
    if manager is not None:
        manager.terminate()
        manager.communicate(timeout=10)
    server.terminate()
    server.wait(timeout=10)
(root/"results.json").write_text(json.dumps(records, indent=2))
(destination/"cli-latest.json").write_text(json.dumps({"path":str(root)}))
print("gpu-fallback: real native faults and unchanged CLI show passed; "+str(root))
