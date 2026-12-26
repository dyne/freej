#!/usr/bin/env python3
"""Verify real installed Vulkan draws, pixels, publication reuse and fallback."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import select
import shutil
import struct
import subprocess
import tempfile
import time
import zlib


def require(value, message):
    if not value:
        raise RuntimeError(message)


def png(path, width, height, pixels):
    def chunk(name, data):
        return struct.pack(">I", len(data))+name+data+struct.pack(">I", zlib.crc32(name+data))
    rows = b"".join(b"\0"+pixels[y*width*4:(y+1)*width*4] for y in range(height))
    path.write_bytes(b"\x89PNG\r\n\x1a\n"+chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0))+
                     chunk(b"IDAT", zlib.compress(rows))+chunk(b"IEND", b""))


def expected(tick):
    pixels = [0xff000000|(0x234567 if (x//20+y//20)%2 else 0x9abcde)
              for y in range(300) for x in range(400)]
    vx, vy = 40+tick%31, 30+tick%23
    for y in range(48):
        for x in range(64):
            pixels[(y+vy)*400+x+vx] = (0xff000000|((tick*17+x*7)&255)<<16|
                                      ((tick*3+y*29)&255)<<8|((tick*11+x*13+y*3)&255))
    lx, ly = 45+tick%73, 35+tick%41
    corners = {(0,0):0xffff0000, (16,0):0xff00ff00, (0,8):0xff0000ff, (16,8):0xffffff00}
    for y in range(9):
        for x in range(17):
            source = (0,127,255)[(x+y)%3]<<24|(x*13+17)<<16|(y*23+19)<<8|(x*7+y*11+3)
            source = corners.get((x,y), source)
            if tick>=60 and (x,y)==(8,4):
                source = 0xffed31a7
            before, alpha = pixels[(y+ly)*400+x+lx], source>>24
            after = 0xff000000
            for shift in (0,8,16):
                after |= ((((source>>shift)&255)*alpha+((before>>shift)&255)*(255-alpha))//255)<<shift
            pixels[(y+ly)*400+x+lx] = after
    return struct.pack("<120000I", *pixels)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--freej", type=Path, default=Path("/usr/bin/freej"))
    parser.add_argument("--observer", type=Path, required=True)
    parser.add_argument("--scratch", type=Path, required=True)
    args = parser.parse_args()
    freej, observer = args.freej.resolve(), args.observer.resolve()
    require(freej.is_file() and observer.is_file(), "installed CLI/probe missing")
    destination = args.scratch.resolve()
    destination.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix="run-", dir=destination))
    (destination/"latest.json").write_text(json.dumps({"path":str(root)})+"\n")
    start = time.monotonic()
    records, hashes, sequences = [], {}, []
    env = dict(os.environ, SDL_VIDEO_DRIVER="x11", SDL_VIDEODRIVER="x11", SDL_AUDIODRIVER="dummy")
    for key in ("LD_PRELOAD", "FREEJ_INSTALLED_PROBE", "FREEJ_INSTALLED_READBACK"):
        env.pop(key, None)
    forced = env.get("FREEJ_GPU_TEST_ICD")
    if forced:
        require(Path(forced).is_file(), "forced ICD missing")
        env.update(VK_DRIVER_FILES=forced, VK_ICD_FILENAMES=forced)
    script = """set_clear_all(); set_fps(1000);
on_show_frame(function() { echo("INSTALLED_TICK "+JSON.stringify(show_time())); });
for (var tick=0; tick<120; ++tick) run(0);
echo("INSTALLED_DONE"); quit();
"""

    def run(name, mode, instrument=True, readback=False, invalid=False, plain=False):
        directory = root/name
        directory.mkdir()
        current = dict(env)
        if invalid:
            current.update(VK_DRIVER_FILES=str(root/"absent.json"), VK_ICD_FILENAMES=str(root/"absent.json"))
        if instrument:
            current.update(LD_PRELOAD=str(observer), FREEJ_INSTALLED_PROBE="1")
        if readback:
            current["FREEJ_INSTALLED_READBACK"] = "1"
        text = script
        if plain:
            png(directory/"base.png", 400, 300, bytes((35,69,103,255))*120000)
            png(directory/"logo.png", 17, 9, bytes(v for y in range(9) for x in range(17)
                for v in (x*13+17,y*23+19,x*7+y*11+3,(0,127,255)[(x+y)%3])))
            text = """var bg=new ImageLayer(); bg.open("base.png"); add_layer(bg);
var logo=new ImageLayer(); logo.open("logo.png"); add_layer(logo);
logo.set_position(7,11); logo.set_blit("SRCALPHA");
"""+script.replace("tick<120", "tick<4")
        (directory/"show.js").write_text(text)
        command = [str(freej),"--gpu",mode,"-D","1","-s","400x300","-j","show.js"]
        began = time.time()
        status = None
        with (directory/"cli.log").open("wb") as logfile:
            try:
                status = subprocess.run(command, cwd=directory, env=current, stdout=logfile,
                    stderr=subprocess.STDOUT, timeout=max(1,55-(time.monotonic()-start))).returncode
            except subprocess.TimeoutExpired:
                pass  # subprocess.run killed and collected its child; retain partial output.
        logdata = (directory/"cli.log").read_bytes()
        record = dict(case=name, argv=command, cwd=str(directory), exit=status,
                      observedAt=began, completedAt=time.time(), instrumented=instrument,
                      readback=readback, invalidICD=invalid, timedOut=status is None,
                      logSHA256=hashlib.sha256(logdata).hexdigest())
        records.append(record)
        (root/"runs.json").write_text(json.dumps(records,indent=2)+"\n")
        output = logdata.decode(errors="replace")
        failure = invalid and mode=="vulkan"
        require(status==(2 if failure else 1), f"{name}: CLI exit {status}; timeout={status is None}")
        if failure:
            require("requested=vulkan probed=no-device" in output and "available=no" in output and
                    "reason=no-device" in output and
                    "INSTALLED_TICK" not in output and "stage=present" not in output, "explicit failure entered show")
            return
        ticks = [json.loads(line.split("INSTALLED_TICK ",1)[1])
                 for line in output.splitlines() if line.startswith("INSTALLED_TICK ")]
        count = 4 if plain else 120
        require(len(ticks)==count and output.count("INSTALLED_DONE")==1, f"{name}: callback counts")
        require(all(row["frame"]==i and row["num"]==i and row["den"]==1000
                    for i,row in enumerate(ticks)), f"{name}: script clock/replay")
        gpu = mode=="vulkan"
        if invalid:
            require("requested=auto probed=no-device" in output and "available=no used=cpu reason=no-device" in output,
                    "invalid auto did not actually fail device discovery")
        require(("used=vulkan stage=present" in output)==gpu, f"{name}: presentation route")
        if gpu:
            summaries = re.findall(r"GPU live closed frames=(\d+) presents=(\d+) draws=(\d+) cpu_frames=(\d+)", output)
            require(any(int(f)==count and int(p)>=count and int(d)>=count and int(c)==0
                        for f,p,d,c in summaries), f"{name}: actual installed GPU work")
        if not instrument:
            return
        rows = [json.loads(line) for line in (directory/"trace.ndjson").read_text().splitlines()]
        require([row["tick"] for row in rows]==list(range(120)), f"{name}: native composition count")
        if gpu:
            require([r["logoUploads"] for r in rows]==[1]*60+[2]*60, "motion reuploaded logo")
            require(rows[-1]["uploads"]==400*300*4+120*64*48*4+2*17*9*4, "unexpected uploads")
            require(rows[-1]["presents"]==120 and rows[-1]["draws"]>=360, "missing Vulkan work")
            require(rows[-1]["downloads"]==(120*400*300*4 if readback else 0), "download boundary")
        else:
            require(rows[-1]["uploads"]==rows[-1]["downloads"]==rows[-1]["draws"]==0, "CPU used GPU")
            require(rows[-1]["cpuPresents"]==120, "CPU presentation count")
        if readback:
            hashes[name] = {}
            for tick in (0,59,60,119):
                actual = (directory/f"frame-{tick}.bgra").read_bytes()
                reference = expected(tick)
                require(len(actual)==len(reference), f"{name}: capture extent")
                if actual!=reference:
                    n = next(i for i,(a,b) in enumerate(zip(actual,reference)) if a!=b)
                    raise RuntimeError(f"{name}: pixels tick={tick} x={n//4%400} y={n//1600} "
                                       f"channel={n%4} actual={actual[n]} expected={reference[n]}")
                hashes[name][str(tick)] = hashlib.sha256(actual).hexdigest()
            pixels = [json.loads(line) for line in (directory/"pixels.ndjson").read_text().splitlines()]
            require([p["tick"] for p in pixels]==list(range(120)), "logical readback tick count")
            sequences.append([p["fnv64"] for p in pixels])
            record.update(frameHashes=hashes[name],allTickFNV64=sequences[-1])
            (root/"runs.json").write_text(json.dumps(records,indent=2)+"\n")

    run("plain-vulkan","vulkan",instrument=False,plain=True)
    run("display-vulkan","vulkan")
    run("cpu","off",readback=True)
    run("vulkan","vulkan",readback=True)
    run("auto-invalid","auto",readback=True,invalid=True)
    run("explicit-invalid","vulkan",invalid=True)
    require(hashes["cpu"]==hashes["vulkan"]==hashes["auto-invalid"], "matched installed frame hashes")
    require(len(sequences)==3 and sequences[0]==sequences[1]==sequences[2], "all tick hashes")
    elapsed = time.monotonic()-start
    require(elapsed<60, "ready smoke exceeded one minute")
    (root/"summary.json").write_text(json.dumps(dict(seconds=elapsed,runs=6,ticks=120,frameHashes=hashes,
        hardwareClaim=False),indent=2)+"\n")
    print(f"Installed Vulkan smoke passed: 6 processes, 120 ticks per vertical pass, {elapsed:.3f}s.")


if __name__=="__main__":
    server = None
    try:
        if not os.environ.get("DISPLAY"):
            if not shutil.which("Xvfb") and not os.environ.get("FREEJ_GPU_TEST_ICD"):
                raise SystemExit(77)
            read_fd, write_fd = os.pipe()
            server = subprocess.Popen(["Xvfb","-displayfd",str(write_fd),"-screen","0","800x600x24",
                                       "-nolisten","tcp","-ac"], pass_fds=(write_fd,),
                                      stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL)
            os.close(write_fd)
            try:
                require(select.select([read_fd],[],[],10)[0], "Xvfb readiness timeout")
                display = os.read(read_fd,32).decode().strip()
                require(display.isdecimal(), "invalid Xvfb display")
                os.environ["DISPLAY"] = ":"+display
            finally:
                os.close(read_fd)
        main()
    finally:
        if server is not None:
            server.terminate()
            server.wait(timeout=10)
