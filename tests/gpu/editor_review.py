"""Paired production review windows, real X events and independent CPU pixels."""
import ctypes as C
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import time

sys.path.insert(0,str(Path(__file__).parents[1]/"editor"))
from test_play import await_marker, await_title, capture_window, key, owned, x11, xlib

cli=Path(sys.argv[1]).resolve()
parent=Path(sys.argv[2]).resolve();parent.mkdir(parents=True,exist_ok=True)
root=Path(tempfile.mkdtemp(prefix="run-",dir=parent))
(parent/"latest.json").write_text(json.dumps(dict(path=str(root))))
q=lambda n,d=1:dict(num=n,den=d)
env=dict(os.environ,SDL_AUDIO_DRIVER="dummy",SDL_VIDEO_DRIVER="x11",SDL_RENDER_DRIVER="software")
if env.get("FREEJ_GPU_TEST_ICD"):
    env.update(VK_DRIVER_FILES=env["FREEJ_GPU_TEST_ICD"],VK_ICD_FILENAMES=env["FREEJ_GPU_TEST_ICD"])
rgb=bytes(v%256 for y in range(24) for x in range(32) for v in (x*7+y*13,y*11+x*3,231-x*5-y*2))
ffenv=env.copy();ffenv.pop("LD_LIBRARY_PATH",None)
subprocess.run(["ffmpeg","-v","error","-f","rawvideo","-pix_fmt","rgb24","-s","32x24","-framerate","1","-i","-",
                "-c:v","rawvideo","-threads","1",str(root/"source.mov")],input=rgb,env=ffenv,check=True)
base=dict(format="freej-edit",version=2,id="review",revision=1,assets=[dict(id="a",path="source.mov")],
          tracks=[dict(id="v",kind="video")],clips=[dict(id="clip",asset="a",track="v",stream=0,at=q(0),
          range=dict(unit="frames",start=0,end=1),fade_in=q(0),fade_out=q(0),transform=dict(fit="fit",rotation=0,crop=dict(x=0,y=0,width=32,height=24),controls=dict(opacity=dict(value=.4,interpolation="linear",keys=[]))))],
          default_layout="--gpu",layouts=[dict(id="--gpu",canvas=dict(width=320,height=180)),dict(id="Portrait",canvas=dict(width=180,height=320))],
          cadence=q(25),audio=dict(sample_rate=48000,channels=2))
observations=[];markers_seen=[]
def click(d,win,x,y):
    d.x.XWarpPointer.argtypes=[C.c_void_p,C.c_ulong,C.c_ulong,C.c_int,C.c_int,C.c_uint,C.c_uint,C.c_int,C.c_int]
    d.x.XWarpPointer(d.ptr,0,win,0,0,0,0,int(x),int(y))
    xt=C.CDLL("libXtst.so.6");xt.XTestFakeButtonEvent.argtypes=[C.c_void_p,C.c_uint,C.c_int,C.c_ulong]
    for pressed in (1,0):assert xt.XTestFakeButtonEvent(d.ptr,1,pressed,0)
    d.x.XSync(C.c_void_p(d.ptr),0)
def shot(d,win,path,reference=None,marker=None,process=None):
    if reference is not None:
        record=await_marker(d,process,win,reference,marker,path)
        markers_seen.append(dict(capture=path.name,**record))
        (root/"markers.json").write_text(json.dumps(markers_seen,indent=2))
    return capture_window(d,win,path)
with x11(root,env,screen="1440x1440x24") as display_name:
    env["DISPLAY"]=display_name
    probe=subprocess.run([str(cli),"--gpu=vulkan","--gpu-info"],env=env,capture_output=True,timeout=30)
    (root/"device-probe.log").write_bytes(probe.stdout+probe.stderr)
    if probe.returncode and not env.get("FREEJ_GPU_TEST_ICD"):
        print("Vulkan runtime unavailable; explicit ICD required to qualify review windows")
        sys.exit(77)
    assert probe.returncode==0,(probe.returncode,probe.stderr[-500:])
    display=xlib["Display"](display_name)
    try:
        for width,height in ((1280,720),(720,1280)):
            for scale in (1,1.5):
                pairs={}
                for mode in ("off","vulkan"):
                    case=f"{width}x{height}-{scale}-{mode}"
                    project=root/(case+"-project.json");project.write_text(json.dumps(base))
                    command=[str(cli),"edit","preview",str(project),"--screen","--layout","--gpu","--start","00:00:00",
                             "--pause-at","00:00:00","--gpu",mode,"--font-scale",str(scale),"--timings"]
                    with owned(command,root,env,case) as process:
                        win=await_title(display,process,"--gpu | Sequence 00:00:00.000","Paused")
                        display.x.XMoveResizeWindow.argtypes=[C.c_void_p,C.c_ulong,C.c_int,C.c_int,C.c_uint,C.c_uint]
                        display.x.XMoveResizeWindow(display.ptr,win,0,0,width,height);display.x.XSync(C.c_void_p(display.ptr),0)
                        display.x.XWarpPointer.argtypes=[C.c_void_p,C.c_ulong,C.c_ulong,C.c_int,C.c_int,C.c_uint,C.c_uint,C.c_int,C.c_int]
                        display.x.XWarpPointer(display.ptr,0,win,0,0,0,0,0,0)
                        # A real focus event acknowledges the resized surface.
                        key(display,win,ord("n"));await_title(display,process,"Add note")
                        key(display,win,0xff1b);await_title(display,process,"--gpu | Sequence 00:00:00.000 | clip source 00:00:00.000 | Paused",exact=True)
                        area=int(height/scale)-72;logical_width=int(width/scale)
                        panel_x=(logical_width-min(logical_width-16,560))/2
                        panel_y=max(0,area-132)
                        approval_x=(logical_width-min(380,logical_width-24))/2
                        markers={"review":(panel_x+12,panel_y+11,80,10),"note":(panel_x+12,panel_y+11,80,10),
                                 "status":(8,area-15,80,10),"approval":(approval_x+12,max(0,area-106)+11,80,10),
                                 "approved":(8,area-15,80,10),"switched":(12,area+9,80,14)}
                        def take(state):
                            marker=tuple(int(value*scale)for value in markers[state])
                            return shot(display,win,root/(case+"-"+state+".png"),pairs.get("off",{}).get(state),marker,process)
                        images={"review":take("review")}
                        click(display,win,(logical_width-70)*scale,(area+62)*scale)
                        await_title(display,process,"Add note")
                        for c in "review ink":key(display,win,ord(c))
                        x=(logical_width-min(logical_width-16,560))/2
                        y=max(0,area-132)
                        # Observe the final character's glyph through X11 before
                        # capturing; keyboard enqueue is not presentation.
                        deadline=time.monotonic()+5
                        while True:
                            image=display.x.XGetImage(display.ptr,win,int((x+82)*scale),int((y+32)*scale),int(18*scale),int(24*scale),C.c_ulong(-1).value,2)
                            assert image
                            try:visible=any(display.x.XGetPixel(image,col,row)&0xff0000>=0xd00000 for row in range(int(24*scale))for col in range(int(18*scale)))
                            finally:display.x.XDestroyImage(image)
                            if visible:break
                            assert process.poll() is None and time.monotonic()<deadline,"final typed glyph absent"
                            time.sleep(.01)
                        # HOME is enqueued after every character. Its caret is a
                        # visible acknowledgment that the entire text settled.
                        key(display,win,0xff50)
                        while True:
                            image=display.x.XGetImage(display.ptr,win,int((x+18)*scale)-2,int((y+35)*scale),5,int(8*scale),C.c_ulong(-1).value,2)
                            assert image
                            try:home=any(all(display.x.XGetPixel(image,col,row)&0xffffff==0x8bd9cf for row in range(int(8*scale)))for col in range(5))
                            finally:display.x.XDestroyImage(image)
                            if home:break
                            assert process.poll() is None and time.monotonic()<deadline,"HOME caret absent"
                            time.sleep(.01)
                        images["note"]=take("note")
                        click(display,win,(x+55)*scale,(y+97)*scale)
                        await_title(display,process,"Saved note-1")
                        images["status"]=take("status")
                        key(display,win,ord("a"));await_title(display,process,"Confirm approval")
                        images["approval"]=take("approval")
                        key(display,win,0xff0d);await_title(display,process,"Approved --gpu")
                        images["approved"]=take("approved")
                        click(display,win,(logical_width-100)*scale,(area+36)*scale)
                        await_title(display,process,"Portrait | Sequence 00:00:00.000","Paused")
                        images["switched"]=take("switched")
                        key(display,win,ord("q"));assert process.wait(timeout=10)==0
                    log=(root/(case+".log")).read_text()
                    assert re.search(r"picture_frames=2(?: |$)",log),log[-2000:]
                    if mode=="vulkan":
                        counts=re.search(r"review_gpu presents=(\d+) preparations=(\d+) ui_upload_bytes=(\d+) downloads=(\d+)",log)
                        assert counts and int(counts[1])>5 and int(counts[2])==2 and counts[4]=="0" and "review_present full_composite_uploads=0" in log,log[-2000:]
                        work=re.search(r"review_gpu draws=(\d+) pipeline_builds=(\d+) source_upload_bytes=(\d+) ui_peak_bytes=(\d+)",log)
                        assert work and int(work[1])==2 and work[2]=="1" and int(work[3])>0 and int(work[4])<=256*1024*1024,log[-2000:]
                    else:assert "review_gpu driver=" not in log
                    pairs[mode]=images
                for state in pairs["off"]:
                    a,w,h=pairs["off"][state];b,bw,bh=pairs["vulkan"][state]
                    assert (w,h)==(bw,bh)==(width,height)
                    errors=[abs(x-y)for x,y in zip(a,b)]
                    maximum=max(errors);over=sum(x>1 for x in errors)
                    observations.append(dict(width=w,height=h,font_scale=scale,state=state,maximum=maximum,over_threshold=over,
                        cpu=hashlib.sha256(a).hexdigest(),gpu=hashlib.sha256(b).hexdigest()))
                    (root/"comparisons.json").write_text(json.dumps(observations,indent=2))
                    assert over==0,(width,height,scale,state,maximum,over)
        # Exercise the production play route and successive admitted ticks.
        project=root/"transport-project.json";project.write_text(json.dumps(base))
        command=[str(cli),"edit","play",str(project),"--gpu","vulkan","--pause-at","00:00:00","--timings"]
        with owned(command,root,env,"playing") as process:
            win=await_title(display,process,"Paused")
            key(display,win,ord(" "))
            await_title(display,process,"End",timeout=20)
            key(display,win,ord("q"));assert process.wait(timeout=10)==0
        log=(root/"playing.log").read_text()
        counts=re.search(r"review_gpu presents=(\d+) preparations=(\d+)",log)
        assert counts and int(counts[1])>2 and int(counts[2])>2 and "review_present full_composite_uploads=0" in log,log[-2000:]
    finally:display.x.XCloseDisplay(display.ptr)
print(f"PASS gpu-review-window: {len(observations)} paired states; real pointer targets, no UI decode or composite uploads")
