"""Verify native writer-input capture independently of scaled preview tiles."""
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

binary,scratch=Path(sys.argv[1]).resolve(),Path(sys.argv[2]).resolve()
scratch.mkdir(parents=True,exist_ok=True)
root=Path(tempfile.mkdtemp(prefix='run-',dir=scratch));capture=root/'native';capture.mkdir()
script=root/'show.js'
script.write_text('var a=new VectorLayer(400,300);add_layer(a);a.start();'
 'for(var i=0;i<3;i++){a.draw(g=>g.clear(i===0?0x7137e5ff:i===1?0xff0000ff:0x00ff00ff));run(0);}quit();')
env=dict(os.environ,SDL_VIDEO_DRIVER='dummy',SDL_AUDIO_DRIVER='dummy',FREEJ_TEST_PACING_CLOCK='step',
 FREEJ_DRAWING_CUES='0,2',FREEJ_DRAWING_CUE_DIRECTORY=str(capture))
command=[str(binary),'edit','preview','--show',str(script),'--size','400','300','--fps','30',
 '--frames','0,2','-o',str(root/'sheet.png')]
p=subprocess.run(command,cwd=root,env=env,capture_output=True,timeout=20)
(root/'stdout.log').write_bytes(p.stdout);(root/'stderr.log').write_bytes(p.stderr)
report=dict(command=command,exit=p.returncode,selected=[0,2],nativeSize=[400,300],capture=str(capture))
(root/'results.json').write_text(json.dumps(report,indent=2)+'\n')
assert p.returncode==0,(root/'stderr.log')
assert sorted(x.name for x in capture.iterdir())==['0.rgba','2.rgba']
for index,pixel in [(0,bytes([113,55,229,255])),(2,bytes([0,255,0,255]))]:
 raw=(capture/f'{index}.rgba').read_bytes()
 assert raw==pixel*(400*300),('native cue differs',index,len(raw))
width,height=struct.unpack('>II',(root/'sheet.png').read_bytes()[16:24])
assert (width,height)==(780,318),'preview tile scaling control changed'
report.update(passed=2,failed=0,skipped=0,previewSize=[width,height],nativeBytes=400*300*4)
(root/'results.json').write_text(json.dumps(report,indent=2)+'\n')
print(json.dumps(report))
