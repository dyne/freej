"""Actual clock admission, native output lifetimes, rational audio and export."""
import copy
import datetime
from fractions import Fraction
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import wave

cpu,cli,parent=map(lambda p:Path(p).resolve(),sys.argv[1:4])
profile=sys.argv[4]
gpu=Path(sys.argv[5]).resolve() if len(sys.argv)>5 else None
parent.mkdir(parents=True,exist_ok=True);root=Path(tempfile.mkdtemp(prefix="run-",dir=parent));(parent/"latest.json").write_text(json.dumps(dict(path=str(root))))
env=dict(os.environ,HOME=str(root),SDL_VIDEODRIVER="offscreen",SDL_AUDIODRIVER="dummy",MESA_SHADER_CACHE_DISABLE="true")
if env.get("FREEJ_GPU_TEST_ICD"):env.update(VK_DRIVER_FILES=env["FREEJ_GPU_TEST_ICD"],VK_ICD_FILENAMES=env["FREEJ_GPU_TEST_ICD"])
sha=lambda b:hashlib.sha256(b).hexdigest();commands=[]
def run(name,argv,data=None,ffmpeg=False):
    e=env.copy()
    if ffmpeg:e.pop("LD_LIBRARY_PATH",None)
    start=datetime.datetime.now(datetime.timezone.utc).isoformat();r=subprocess.run(list(map(str,argv)),input=data,env=e,capture_output=True,timeout=60)
    (root/(name+".stdout")).write_bytes(r.stdout);(root/(name+".stderr")).write_bytes(r.stderr)
    commands.append(dict(name=name,command=list(map(str,argv)),cwd=os.getcwd(),exit=r.returncode,observedAt=start,
                         completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),stdout=sha(r.stdout),stderr=sha(r.stderr)))
    (root/"commands.json").write_text(json.dumps(commands,indent=2)+"\n")
    assert r.returncode==0,(name,r.returncode,r.stdout[-500:],r.stderr[-500:]);return r.stdout
q=lambda n,d=1:dict(num=n,den=d)
for n in (0,1):
    rgb=bytes(c%256 for t in range(5) for y in range(12) for x in range(16)
              for c in (x*17+t*31+n*79,y*21+t*11+n*23,x*5+y*9+t*7+n*53))
    run("video"+str(n),["ffmpeg","-v","error","-y","-f","rawvideo","-pix_fmt","rgb24","-s","16x12","-framerate","30000/1001","-i","-",
                          "-c:v","rawvideo","-threads","1","-aspect","2:1",root/(str(n)+".mov")],rgb,True)
samples=[(1000+i%97,-2000-i%89)for i in range(12000)]
with wave.open(str(root/"sound.wav"),"wb") as audio:
    audio.setparams((2,2,48000,0,"NONE","not compressed"));audio.writeframes(struct.pack("<"+"h"*24000,*(v for pair in samples for v in pair)))
def control(value):return dict(value=value,interpolation="hold",keys=[])
def clip(n):return dict(id="clip"+str(n),asset="asset"+str(n),track="upper" if n else "lower",stream=0,at=q(1001 if n else 0,30000),
    range=dict(unit="frames",start=0,end=4 if n else 5),fade_in=q(1001 if n else 0,15000),fade_out=q(0),
    transform=dict(fit="fit",rotation=90 if n else 270,crop=dict(x=1,y=1,width=11,height=9),controls=dict(opacity=control(.499999999 if n else .1),x=control(.5))))
base=dict(format="freej-edit",version=2,id="lifetime",revision=137,assets=[dict(id="asset"+str(n),path=str(n)+".mov")for n in (0,1)]+[dict(id="sound",path="sound.wav")],
          tracks=[dict(id=n,kind="video")for n in ("lower","upper")]+[dict(id="sound-track",kind="audio")],clips=[clip(1),clip(0),
          dict(id="audio-clip",asset="sound",track="sound-track",stream=0,at=q(0),range=dict(unit="time",start=q(13,48000),end=q(9613,48000)),fade_in=q(0),fade_out=q(0),transform=None)],
          canvas=dict(width=19,height=17),cadence=q(30000,1001),audio=dict(sample_rate=48000,channels=2))
def capture(name,doc,driver,mode):
    project=root/(name+".json");project.write_text(json.dumps(doc));out=root/name;run(name,[driver,project,out,mode]);return out,json.loads((out/"report.json").read_text())
expected_pcm=struct.pack("<"+"f"*19200,*(v/32768 for pair in samples[13:9613]for v in pair))
comparisons=[]
for name,doc,mode in (("normal",base,"controls"),("hidden",copy.deepcopy(base),"gpu"),
                      ("fallback",copy.deepcopy(base),"gpu"),("mixed",copy.deepcopy(base),"controls")):
    if name=="hidden":
        for c in doc["clips"][:2]:c["transform"]["controls"]["opacity"]=control(.000000001);c["fade_in"]=q(0)
    if name=="fallback":
        for clip_entry in doc["clips"][:2]:clip_entry["transform"]["sampling"]="lanczos"
    if name=="mixed":doc["clips"][0]["transform"]["sampling"]="lanczos"
    a,ar=capture(name+"-cpu",doc,cpu,"controls" if mode=="controls" else "cpu")
    b,br=capture(name+"-gpu",doc,gpu or cpu,mode)
    assert br["gpu"]==bool(gpu and name!="fallback")
    expected_spans=[1602,1602,1601,1602,1601,1592]
    assert len(ar["frames"])==len(br["frames"])==6
    assert ar["frames"]==br["frames"]
    assert [f["end_sample"]-f["first_sample"]for f in br["frames"]]==expected_spans
    assert (a/"audio.f32").read_bytes()==(b/"audio.f32").read_bytes()==expected_pcm
    if mode=="controls":
        assert len(ar["barriers"])==6 and len(br["barriers"])==(17 if gpu else 6)
        assert ("uhd-byte-budget" in br["barriers"])==bool(gpu)
        assert ("uhd-upload-fence-lag" in br["barriers"])==bool(gpu)
    hashes=[]
    for frame in range(6):
        left=(a/f"frame-{frame}.rgba").read_bytes();right=(b/f"frame-{frame}.rgba").read_bytes();assert left==right,(name,frame)
        assert len(left)==19*17*4
        assert all(left[i+3] or left[i:i+3]==b"\0\0\0" for i in range(0,len(left),4)),"published hidden RGB"
        hashes.append(sha(left))
    case=dict(name=name,pixels=6*19*17,hashes=hashes,audio=sha(expected_pcm),barriers=br["barriers"])
    if gpu and name=="mixed":
        reference=root/"mixed-reference.mkv"
        movie=root/"mixed-export.mkv"
        run("mixed-reference",[cli,"--gpu=off","edit","render",root/"mixed-cpu.json","-o",reference,"--json"])
        report=json.loads(run("mixed-export",[cli,"--gpu=vulkan","edit","render",root/"mixed-gpu.json","-o",movie,"--json"]))
        # The lower clip draws before the fractional-opacity Lanczos clip
        # appears. Four ticks use CPU, followed by an empty Vulkan canvas.
        assert (report["composition_gpu_frames"],report["composition_gpu_draws"],
                report["composition_cpu_fallback_frames"],report["composition_gpu_readback_bytes"])==(2,1,4,2*19*17*4),report
        assert report["video_encoder"]=="ffv1" and report["frames"]==6 and report["samples"]==9600,report
        assert reference.read_bytes()==movie.read_bytes(),"mixed FFV1, PCM or timing differed from CPU"
        case["export_sha256"]=sha(movie.read_bytes())
        case["export"]=report
    comparisons.append(case)
project=root/"offline.json";project.write_text(json.dumps(base));offline=[]
for mode in (profile,):
    movie=root/(mode+".mkv");run("render-"+mode,[cli,"edit","render",project,"-o",movie,"--json"])
    pixels=run("decode-"+mode,["ffmpeg","-v","error","-i",movie,"-map","0:v","-fps_mode","passthrough","-pix_fmt","rgba","-threads","1","-f","rawvideo","-"],ffmpeg=True)
    pcm=run("pcm-"+mode,["ffmpeg","-v","error","-i",movie,"-map","0:a","-f","f32le","-"],ffmpeg=True)
    offline.append(dict(mode=mode,video=sha(pixels),audio=sha(pcm),bytes=len(pixels),pcm_bytes=len(pcm)))
(root/"comparisons.json").write_text(json.dumps(dict(cases=comparisons,offline=offline,mismatches=0),indent=2)+"\n")
print(f"PASS gpu-edit-lifetime: {len(comparisons)} exact six-frame comparisons, rational stereo spans, barriers, hidden RGB and offline {profile} profile")
