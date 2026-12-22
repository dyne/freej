"""Scalar geometry plus actual SequenceSource transparent/interleaved raster."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys

driver, root = Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve()
root.mkdir(parents=True, exist_ok=True)
subprocess.run([driver], check=True)
negative=subprocess.run([driver,"wrong-rotation"],capture_output=True,text=True)
assert negative.returncode==1 and "legacy scalar sampling mismatch" in negative.stderr
print("PASS wrong-rotation negative control rejected")
env = dict(os.environ)
env.pop("LD_LIBRARY_PATH", None)
rgb = bytes(v for y in range(7) for x in range(9) for v in (x*23, y*31, (x+y)*11))
movie = root / "gradient.mkv"
subprocess.run(["ffmpeg", "-v", "error", "-y", "-f", "rawvideo", "-pixel_format", "rgb24",
                "-video_size", "9x7", "-framerate", "25", "-i", "-", "-c:v", "ffv1",
                "-pix_fmt", "bgr0", str(movie)], input=rgb*3, env=env, check=True)
q = lambda n, d=1: dict(num=n, den=d)
def clip(name, track, rotation, opacity):
    return dict(id=name, asset="gradient", track=track, stream=0, at=q(0),
                range=dict(unit="frames", start=0, end=3), fade_in=q(0), fade_out=q(0),
                transform=dict(fit="fit", rotation=rotation, crop=dict(x=1,y=1,width=5,height=3),
                               controls={k:dict(value=v, interpolation="hold", keys=[])
                                         for k,v in (("opacity",opacity),("x",-.5 if rotation==270 else 1.5),("scale",1))}))
doc = dict(format="freej-edit", version=2, id="Layout", revision=1,
           assets=[dict(id="gradient", path=movie.name)],
           tracks=[dict(id="lower",kind="video"),dict(id="upper",kind="video")],
           # Deliberately interleave document order and track paint order.
           clips=[clip("upper-clip", "upper", 270, .5),clip("lower-clip", "lower", 90, 1)],
           canvas=dict(width=7,height=13), cadence=q(25), audio=dict(sample_rate=48000,channels=1))
project=root/"project.json"; project.write_text(json.dumps(doc))
actual=root/"actual.argb"
subprocess.run([driver,project,actual],check=True)
# Independent continuous nearest scalar equations, including inverted exact ties.
expected=[0]*(7*13)
for rotation,alpha in ((90,1),(270,.5)):
    w,h=3,5;scale=min(7/w,13/h);left=(7-w*scale)/2+(-.5 if rotation==270 else 1.5);top=(13-h*scale)/2
    for y in range(13):
        for x in range(7):
            u=(x+.5-left)/(scale*w);v=(y+.5-top)/(scale*h)
            if not (0<=u<1 and 0<=v<1): continue
            sx,sy=(1-v,u) if rotation==90 else (v,1-u)
            ix,iy=1+min(4,int(sx*5)),1+min(2,int(sy*3))
            color=rgb[(iy*9+ix)*3:(iy*9+ix)*3+3];n=y*7+x;old=expected[n]
            if alpha==1 or old>>24==0:
                expected[n]=(255 if alpha==1 else 128)<<24|color[0]<<16|color[1]<<8|color[2]
            else:
                channels=[(c+((old>>s)&255)+1)//2 for c,s in zip(color,(16,8,0))]
                expected[n]=0xff000000|channels[0]<<16|channels[1]<<8|channels[2]
data=struct.pack("="+"I"*len(expected),*expected)
(root/"expected.argb").write_bytes(data)
assert actual.read_bytes()==data, "actual SequenceSource transparent canvas/rotation/interleaved track mismatch"
assert expected.count(0)>0 and any(0<p>>24<255 for p in expected)
print("PASS real SequenceSource odd-crop 90/270 portrait transparent/interleaved: 91 exact words")
