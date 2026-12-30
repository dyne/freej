"""Private Xvfb, forced Vulkan, actual X11 pixels and negative bridge control."""
import json
import os
from pathlib import Path
import select
import shutil
import subprocess
import sys
import tempfile
import datetime
import hashlib
import gzip

driver, destination, window_manager = map(lambda value: Path(value).resolve(), sys.argv[1:4])
extra_modes=sys.argv[4:]
if any(mode not in ("no-fault","no-exception","startup") for mode in extra_modes):
    raise RuntimeError("unknown native negative control")
destination.mkdir(parents=True, exist_ok=True)
run = Path(tempfile.mkdtemp(prefix="run-", dir=destination))
(destination / "latest.json").write_text(json.dumps({"path": str(run)}))
env = dict(os.environ, SDL_VIDEODRIVER="x11", MESA_SHADER_CACHE_DISABLE="true")
forced = env.get("FREEJ_GPU_TEST_ICD")
if not shutil.which("Xvfb"):
    if forced:
        raise RuntimeError("forced GPU presentation requires Xvfb")
    sys.exit(77)
if forced:
    if not Path(forced).is_file():
        raise RuntimeError("explicit ICD missing")
    env.update(VK_DRIVER_FILES=forced, VK_ICD_FILENAMES=forced)
font = Path(env.get("FREEJ_GPU_TEST_FONT", str(Path(__file__).resolve().parents[1] / "editor/fonts/DejaVuSans.ttf")))
if not font.is_file():
    raise RuntimeError("text overlay font missing; set FREEJ_GPU_TEST_FONT")
read_fd, write_fd = os.pipe()
with (run / "xvfb.log").open("w") as log:
    server = subprocess.Popen(
        ["Xvfb", "-displayfd", str(write_fd), "-screen", "0", env.get("FREEJ_GPU_TEST_SCREEN", "1600x1200x24"),
         "-nolisten", "tcp", "-ac"], pass_fds=(write_fd,), stdout=log, stderr=log)
os.close(write_fd)
records = []
manager = None
try:
    if not select.select([read_fd], [], [], 10)[0]:
        raise RuntimeError("Xvfb did not publish readiness")
    display = os.read(read_fd, 32).decode().strip()
    if not display.isdecimal():
        raise RuntimeError("invalid Xvfb display")
    env["DISPLAY"] = ":" + display
    manager = subprocess.Popen([window_manager], env=env, stdout=subprocess.PIPE,
                               stderr=subprocess.PIPE)
    if not select.select([manager.stdout], [], [], 10)[0] or manager.stdout.readline() != b"ready\n":
        raise RuntimeError("private window manager did not become ready")
    restore_modes=("no-restore-observation","stale-restore") if driver.name=="gpu-present-driver" else ()
    for mode in ("no-bridge", *extra_modes, *restore_modes, "normal"):
        argv=[str(driver),str(run/mode),str(font),mode]
        started=datetime.datetime.now(datetime.timezone.utc).isoformat()
        result = subprocess.run(argv, env=env,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=60)
        (run / (mode + ".log")).write_bytes(result.stdout)
        if driver.name == "gpu-output-isolation-driver":
            compressed = []
            for path in sorted((run / mode).rglob("*")):
                if path.suffix not in (".argb", ".ppm"):
                    continue
                data = path.read_bytes()
                packed = gzip.compress(data, mtime=0)
                target = path.with_suffix(path.suffix + ".gz")
                target.write_bytes(packed)
                if gzip.decompress(target.read_bytes()) != data:
                    raise RuntimeError("lossless capture verification failed")
                compressed.append(dict(path=str(path.relative_to(run)), bytes=len(data),
                    sha256=hashlib.sha256(data).hexdigest(), compressed=str(target.relative_to(run)),
                    compressedBytes=len(packed), compressedSHA256=hashlib.sha256(packed).hexdigest()))
                path.unlink()
            (run / (mode + "-captures.json")).write_text(json.dumps(compressed, indent=2))
        records.append({"case":mode,"argv":argv,"cwd":os.getcwd(),"exit":result.returncode,
                        "observedAt":started,"completedAt":datetime.datetime.now(datetime.timezone.utc).isoformat(),
                        "logSHA256":hashlib.sha256(result.stdout).hexdigest(),
                        "environment":{key:env.get(key) for key in ("DISPLAY","SDL_VIDEODRIVER","VK_DRIVER_FILES","VK_ICD_FILENAMES")}})
        if mode == "no-bridge":
            if result.returncode != 1 or b"actual GPU presentation required" not in result.stdout:
                raise RuntimeError("missing bridge did not discriminate CPU presentation")
        elif mode == "no-fault":
            if result.returncode!=1 or b"actual submit injection reached" not in result.stdout:
                raise RuntimeError("disabled fault did not discriminate recovery")
        elif mode == "no-exception":
            if result.returncode!=1 or b"encoding exception injection reached" not in result.stdout:
                raise RuntimeError("disabled exception did not discriminate recovery")
        elif mode == "no-restore-observation":
            if result.returncode!=1 or b"restored content" not in result.stdout:
                raise RuntimeError("one-read restore control did not reject stale X11 pixels")
            receipt=json.loads((run/mode/"400x300-100-restore.json").read_text())
            if not (receipt['first_mismatches']>0 and receipt['observations']==1 and
                    receipt['present_delta']==1 and not receipt['matched']):
                raise RuntimeError("invalid stale restore negative receipt")
        elif result.returncode:
            raise RuntimeError("forced GPU presentation failed: " + result.stdout.decode())
        if driver.name=="gpu-present-driver" and mode=="normal":
            compositions=[line for line in result.stdout.decode().splitlines() if line.startswith("composition ")]
            expected=[f"composition {width}x{height} font={scale} draws=2 copy_bytes={width*height*4} copy_commands=1"
                      for width,height in ((400,300),(1280,720)) for scale in (100,150)]
            if compositions!=expected:
                raise RuntimeError(f"full-overlap composition copy coverage: {compositions}")
        if mode=="stale-restore":
            receipt=json.loads((run/mode/"400x300-100-restore.json").read_text())
            if not (receipt['first_mismatches']>0 and receipt['observations']>1 and
                    receipt['present_delta']==1 and receipt['matched']):
                raise RuntimeError("delayed restore observation was not exercised")
finally:
    if manager is not None:
        manager.terminate()
        manager.communicate(timeout=10)
    os.close(read_fd)
    server.terminate()
    server.wait(timeout=10)
(run / "results.json").write_text(json.dumps(records, indent=2))
identity=driver.name.removesuffix("-driver")
print(identity + ": negative bridge control and native driver checks passed; " + str(run))
