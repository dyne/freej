"""Compare actual source-texture assembly with the independent CPU painter."""
import copy
import datetime
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
from fractions import Fraction
from editor_overlay_fixture import overlays
sys.path.insert(0,str(Path(__file__).parents[1]/"editor"))
from test_show_ticks import fixture as show_fixture, project as script_project

cpu,cli,root=map(lambda p:Path(p).resolve(),sys.argv[1:4])
modules=Path(sys.argv[4]).resolve()
gpu=Path(sys.argv[5]).resolve() if len(sys.argv)>5 else None
root.mkdir(parents=True,exist_ok=True)
parent=root;root=Path(tempfile.mkdtemp(prefix="run-",dir=parent));(parent/"latest.json").write_text(json.dumps(dict(path=str(root))))
env=dict(os.environ,SDL_VIDEODRIVER="offscreen",SDL_AUDIODRIVER="dummy",MESA_SHADER_CACHE_DISABLE="true")
home=root/"home";plugins=home/".freej/plugins";plugins.mkdir(parents=True)
env["HOME"]=str(home)
if modules.is_dir():
    plugin=modules/"brightness.so"
    if plugin.is_file():shutil.copyfile(plugin,plugins/plugin.name)
forced=env.get("FREEJ_GPU_TEST_ICD")
if forced:env.update(VK_DRIVER_FILES=forced,VK_ICD_FILENAMES=forced)
sha=lambda b:hashlib.sha256(b).hexdigest()
records=[]
def run(name,argv,data=None,ffmpeg=False,effect_trace=None):
    e=env.copy()
    if effect_trace is not None:e["FREEJ_EFFECT_TRACE"]=str(effect_trace)
    if ffmpeg:e.pop("LD_LIBRARY_PATH",None)
    started=datetime.datetime.now(datetime.timezone.utc).isoformat()
    r=subprocess.run(list(map(str,argv)),input=data,env=e,capture_output=True,timeout=60)
    (root/(name+".stdout")).write_bytes(r.stdout);(root/(name+".stderr")).write_bytes(r.stderr)
    records.append(dict(name=name,command=list(map(str,argv)),exit=r.returncode,observedAt=started,
                        completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),stdout=sha(r.stdout),stderr=sha(r.stderr)))
    (root/"commands.json").write_text(json.dumps(records,indent=2)+"\n")
    assert r.returncode==0,(name,r.returncode,r.stdout[-500:],r.stderr[-500:])
    return r.stdout
q=lambda n,d=1:dict(num=n,den=d)
for n,rate in enumerate((25,15)):
    rgb=bytes(c%256 for t in range(5) for y in range(12) for x in range(16)
              for c in (x*17+t*31+n*79,y*21+t*11+n*23,x*5+y*9+t*7+n*53))
    run("fixture"+str(n),["ffmpeg","-v","error","-y","-f","rawvideo","-pix_fmt","rgb24","-s","16x12",
                          "-framerate",rate,"-i","-","-c:v","rawvideo","-threads","1","-aspect","2:1",root/(str(n)+".mov")],rgb,True)
def control(value,keys=()):return dict(value=value,interpolation="linear",keys=[dict(at=q(n,25),value=v)for n,v in keys])
def clip(n):return dict(id="clip"+str(n),asset="asset"+str(n),track="upper" if n else "lower",stream=0,
    at=q(1 if n else 0,25),range=dict(unit="frames",start=0,end=3 if n else 5),fade_in=q(2 if n else 0,25),fade_out=q(1,25),
    transform=dict(fit="fit",rotation=90 if n else 270,crop=dict(x=1,y=1,width=11,height=9),
                   controls=dict(opacity=control(.499999999 if n else .1),scale=control(1,[(0,1),(4,1.25)]),x=control(.5))))
base=dict(format="freej-edit",version=2,id="preview",revision=1,assets=[dict(id="asset"+str(n),path=str(n)+".mov")for n in (0,1)],
          tracks=[dict(id=name,kind="video")for name in ("lower","upper")],clips=[clip(1),clip(0)],
          canvas=dict(width=19,height=17),cadence=q(25),audio=dict(sample_rate=48000,channels=2))
times=["0","1/100","1/50","1/25","1/25","3/25","1/5","6/25","7/25"]
comparisons=[];differences=0;pixels=0
def capture(name,doc,driver,mode,alpha,trace=False,ticks=times):
    project=root/(name+".json");project.write_text(json.dumps(doc));out=root/name
    run(name,[driver,project,out,mode,alpha,*ticks],effect_trace=root/(name+".trace") if trace else None)
    return out,json.loads((out/"report.json").read_bytes())
def compare(name,doc,alpha,reason="none",mode="gpu",hybrid=False,trace=False,ticks=times,cache=False):
    global differences,pixels
    a,ar=capture(name+"-cpu",doc,cpu,"cpu-box" if mode=="box" else "cpu",alpha,trace,ticks)
    b,br=capture(name+"-gpu",doc,gpu or cpu,mode,alpha,trace,ticks)
    expected_gpu=bool(gpu and reason=="none")
    assert br["gpu"]==expected_gpu and br["reason"]==(reason if gpu or reason!="none" else "compiled-out"),br
    if expected_gpu and cache:
        assert br["native_draws"]>0 and br["cpu_spans"]>0 and br["overlay_pixels"]>0,br
        assert not br["cpu_paint_pixels"] and not br["cpu_frames"],br
    elif expected_gpu and hybrid:
        assert br["native_draws"]>0 and br["cpu_spans"]>0 and br["cpu_paint_pixels"]>0,br
        assert br["draws"]==br["native_draws"]+br["cpu_spans"],br
        assert br["peak_bytes"]<=64*1024*1024,br
    elif expected_gpu:
        assert br["cpu_paint_pixels"]==0 and br["pipeline_builds"]==1 and br["peak_bytes"]<=64*1024*1024,br
        assert br["resolutions"]==br["preparations"]==br["draws"]>0,br
        assert br["cached_sources"]==br["cached_source_bytes"]==br["cached_readers"]==0,br
        assert br["upload_bytes"]==4*(br["source_pixels"]+br["coordinate_pixels"]),br
        assert br["coordinate_pixels"]==br["preparations"]*19*2 and br["source_pixels"]<=br["preparations"]*16*12,br
        for frame in br["frames"]:
            for source in frame["sources"]:assert (source["width"],source["height"],source["coordinate_width"],source["coordinate_height"])==(16,12,19,2)
    else:assert br["draws"]==br["upload_bytes"]==br["preparations"]==0,br
    hashes=[]
    for i in range(len(ticks)):
        left=(a/f"frame-{i}.rgba").read_bytes();right=(b/f"frame-{i}.rgba").read_bytes()
        width,height=doc["canvas"]["width"],doc["canvas"]["height"]
        assert len(left)==len(right)==width*height*4
        mismatch=[j for j,(x,y) in enumerate(zip(left,right))if x!=y]
        if mismatch:
            j=mismatch[0];raise AssertionError((name,i,len(mismatch),j//4%width,j//(width*4),"RGBA"[j%4],left[j],right[j]))
        pixels+=len(left)//4;hashes.append(sha(left))
    comparisons.append(dict(name=name,gpu=expected_gpu,reason=br["reason"],hashes=hashes,report=br))
    return a,b
for rotation in (0,90,180,270):
    for fitted in (False,True):
        for alpha in ("opaque","transparent"):
            doc=copy.deepcopy(base);doc["clips"][0]["transform"]["rotation"]=rotation
            if fitted:doc["clips"][0]["transform"]["fit"]="fill"
            compare(f"r{rotation}-fill{int(fitted)}-{alpha}",doc,alpha)
            if fitted:compare(f"r{rotation}-box-{alpha}",doc,alpha,mode="box")
doc=copy.deepcopy(base)
for c in doc["clips"]:c["transform"]["controls"]["opacity"]=control(.000000001);c["fade_in"]=q(0)
compare("hidden-rgb",doc,"transparent")
compare("reset",base,"transparent",mode="reset")
if gpu:
    correct,report=capture("display",base,gpu,"display","opaque")
    assert report["gpu"] and report["download_bytes"]==report["cpu_paint_pixels"]==0 and report["pipeline_builds"]==1
    normal,_=capture("negative-normal",base,gpu,"gpu","transparent")
    wrong,_=capture("negative-order",base,gpu,"wrong-order","transparent")
    assert any((normal/f"frame-{i}.rgba").read_bytes()!=(wrong/f"frame-{i}.rgba").read_bytes()for i in range(len(times)))
    print("PASS wrong-order GPU control differs; display-only download bytes=0")
doc=copy.deepcopy(base);doc["clips"][0]["transform"]["sampling"]="lanczos"
doc["clips"][0]["transform"]["controls"]["opacity"]=control(1)
doc["clips"][0]["fade_in"]=doc["clips"][0]["fade_out"]=q(0)
compare("lanczos",doc,"opaque",hybrid=True)
catalog=json.loads(run("capabilities",[cli,"edit","capabilities","--json"]))
plugin=next(x for x in catalog["effects"]if x["display_name"].lower()=="brightness")
doc=copy.deepcopy(base);doc["canvas"]=dict(width=32,height=24)
doc["clips"][0]["transform"]["controls"]["opacity"]=control(1)
doc["clips"][0]["fade_in"]=doc["clips"][0]["fade_out"]=q(0)
neutral,_=capture("plugin-neutral",doc,cpu,"cpu","transparent")
doc["clips"][0]["effects"]=[dict(id="brightness",plugin=plugin["id"],bypass=False,parameters=dict(p1=control(.75)))]
filtered,_=compare("plugin",doc,"transparent",hybrid=True)
assert any((neutral/f"frame-{i}.rgba").read_bytes()!=(filtered/f"frame-{i}.rgba").read_bytes()for i in range(len(times))),"plugin did not change pixels"
if gpu:
    spec=importlib.util.spec_from_file_location("effect_fixture",Path(__file__).parents[1]/"show-replay/test-effects.py")
    fixture=importlib.util.module_from_spec(spec);spec.loader.exec_module(fixture)
    fixture.build_fixture(plugins,"hybrid-temporal","Hybrid temporal",0,0,["-DTEMPORAL=1","-DHYBRID_TEMPORAL"])
    env["FREEJ_EFFECT_TRACE"]=str(root/"temporal-other.trace")
    catalog=json.loads(run("temporal-capabilities",[cli,"edit","capabilities","--json"],
                           effect_trace=root/"temporal-catalog.trace"))
    temporal=next(item for item in catalog["effects"] if item["display_name"]=="Hybrid temporal")
    doc["clips"][0]["effects"]=[dict(id="temporal",plugin=temporal["id"],bypass=False,parameters={})]
    second=copy.deepcopy(doc["clips"][0]);second.update(id="overlay-b-clip",track="overlay-b")
    second["effects"][0]["id"]="temporal-b"
    second["transform"]["controls"]["x"]=control(7)
    upper=copy.deepcopy(doc["clips"][1]);upper.update(id="top-clip",track="top")
    upper["transform"]["controls"]["scale"]=control(.65)
    doc["tracks"].extend([dict(id=name,kind="video") for name in ("overlay-b","top")])
    doc["clips"].extend([second,upper])
    _,gpu_result=compare("temporal",doc,"transparent",hybrid=True,trace=True)
    report=json.loads((gpu_result/"report.json").read_bytes())
    assert any([source["cpu"] for source in frame["sources"]]==[False,True,True,False] for frame in report["frames"])
    expected_updates=sum(Fraction(1,25)<=Fraction(t)<Fraction(6,25) for t in times)
    for mode in ("cpu","gpu"):
        counts=(root/("temporal-"+mode+".trace")).read_text().splitlines()
        assert counts.count("hybrid-temporal update")==2*expected_updates,counts
    observed,_=capture("temporal-reordered",doc,gpu,"wrong-order","transparent",True)
    assert any((observed/f"frame-{i}.rgba").read_bytes()!=(gpu_result/f"frame-{i}.rgba").read_bytes() for i in range(len(times)))
    doc["effects"]=doc["clips"][0].pop("effects")
    compare("destination-reader",doc,"transparent","editor-effects",trace=True)
font=Path(__file__).parents[1]/"editor/fonts/DejaVuSans.ttf";shutil.copyfile(font,root/"font.ttf")
doc=copy.deepcopy(base);doc["titles"]=[dict(id="title",text="T",begin=q(0),end=q(1,5),
    font=dict(path="font.ttf",sha256=sha(font.read_bytes())),size=8,wrap_width=16,align="left",padding=0,
    foreground="#ffffffff",background="#00000000",outline=dict(width=0,color="#00000000"),
    safe=dict(left=0,right=0,top=0,bottom=0),transform=dict(x=1,y=1,scale=q(1),rotation=0))]
compare("title",doc,"transparent",cache=True)

mixed=overlays(root,copy.deepcopy(base),"asset0","clip0")
overlay_ticks=["0","1/25","1/25","3/25","4/25","1/5","1/25","1/25"]
for alpha in ("opaque","transparent"):
    _,directory=compare("overlays-"+alpha,mixed,alpha,ticks=overlay_ticks,cache=True)
    if gpu:
        report=json.loads((directory/"report.json").read_bytes())
        assert report["upload_bytes"]==4*(report["source_pixels"]+report["coordinate_pixels"]+report["overlay_pixels"]),report
        assert report["download_bytes"]==64*48*4*len(overlay_ticks),report
        counts=[sum(source["overlay"] for source in frame["sources"]) for frame in report["frames"]]
        assert counts==[1,3,3,3,1,0,3,3],counts
        seq=[[(source["incarnation"],source["generation"]) for source in frame["sources"] if source["overlay"]]
             for frame in report["frames"]]
        assert seq[1]==seq[2] and seq[1][:2]==seq[3][:2] and seq[1][2]!=seq[3][2]
        assert seq[6]==seq[7] and seq[1]!=seq[6]
if gpu:
    _,shown=capture("overlay-display",mixed,gpu,"display","opaque",ticks=overlay_ticks)
    assert shown["download_bytes"]==0 and shown["native_draws"]>0 and shown["cpu_spans"]>0,shown
    _,directory=compare("overlay-recreated",mixed,"opaque",mode="recreate",ticks=["1/25"]*4,cache=True)
    recreated=json.loads((directory/"report.json").read_bytes())["frames"]
    assert recreated[0]["epoch"]==recreated[1]["epoch"]!=recreated[2]["epoch"]==recreated[3]["epoch"]
    assert recreated[0]["sources"]==recreated[2]["sources"],recreated
    assert recreated[0]["upload_bytes"]==recreated[2]["upload_bytes"]>recreated[1]["upload_bytes"]==recreated[3]["upload_bytes"],recreated
    script=show_fixture(root,"overlay-motion","0x182039ff")
    animated=json.loads(script_project(root,"overlay-motion",script,"nearest").read_text())
    animated["canvas"]=dict(width=64,height=48)
    animated["titles"]=mixed["titles"]
    env["FREEJ_EDITOR_TEST_ALLOW_SCRIPTS"]="1"
    _,directory=compare("animated-overlay",animated,"opaque",ticks=["0","1/25","2/25","3/25"],cache=True)
    env.pop("FREEJ_EDITOR_TEST_ALLOW_SCRIPTS")
    report=json.loads((directory/"report.json").read_bytes())
    assert report["show_upload_leases"]==4 and not report["source_pixels"],report
    for mode in ("cpu","gpu"):
        log=(root/("animated-overlay-"+mode+".stderr")).read_text().splitlines()
        assert [line for line in log if line.startswith("TICK ")]==[
            "TICK overlay-motion "+str(n) for n in range(4)],log
(root/"commands.json").write_text(json.dumps(records,indent=2)+"\n")
(root/"comparisons.json").write_text(json.dumps(dict(pixels=pixels,mismatches=0,cases=comparisons),indent=2)+"\n")
print(f"PASS gpu-edit-offscreen: {len(comparisons)} cases {pixels} exact pixels, GPU={bool(gpu)}, no hidden CPU canvas")
