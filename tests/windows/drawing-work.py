"""Count actual Cairo entry points separately from dirty straight conversion.

Portable Windows sources on Linux only; no elapsed-time assertions or device
acceleration claims. Full logs and individual results survive behind results.json.
"""
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

sys.path.insert(0,str(Path(__file__).parent))
from drawing import PRELUDE

RADIAL = '''function op(g,i) {
 g.clear(0);for(var x of [4,8]) {
  g.beginRadialGradient(x,5,0,x,5,6);g.addGradientStop(0,0x7137e57f);
  g.addGradientStop(.38,0x40eafe3f);g.addGradientStop(1,0x40eafe00);g.useGradient();g.fillRect(0,0,13,11);
 }g.color(0xffac477f);g.fillRect(i,2,4,5);g.beginPath();g.moveTo(0,i+.5);g.lineTo(13,10);g.stroke();
}'''
LINEAR = '''function op(g,i) {
 g.clear(0);g.beginLinearGradient(i,0,13,11);g.addGradientStop(0,0xff204001);
 g.addGradientStop(.5,0x7137e57f);g.addGradientStop(1,0x40eafefe);g.useGradient();g.fillRect(0,0,13,11);
}'''


def main():
    binary, scratch=Path(sys.argv[1]).resolve(),Path(sys.argv[2]).resolve()
    scratch.mkdir(parents=True,exist_ok=True)
    root=Path(tempfile.mkdtemp(prefix='run-',dir=scratch))
    results=[]
    for name in ['radial-overlap','linear-gradient','canvas-history']:
        here=root/name;here.mkdir()
        history=name=='canvas-history'
        script=PRELUDE+(LINEAR if name=='linear-gradient' else RADIAL)
        if history:script+='unset_clear_all();add_layer(a);a.start();'
        script+='''var stored=a.rgba("straight"),originalSnapshot=Array.from(stored.pixels).join();
for(var i=0;i<3;i++) {
 a.draw(g=>op(g,i));op(b,i);equal(a,b);
 assert(Array.from(stored.pixels).join()===originalSnapshot);
 echo("PIXELS "+bytes(a,"straight").join()+"|"+bytes(a,"premultiplied").join());
'''
        if history:script+='run(0);a.draw(g=>{});run(0);'
        script+='}echo("PASS '+name+'");quit();'
        (here/'show.js').write_text(script)
        env=dict(os.environ,SDL_VIDEO_DRIVER='dummy',SDL_AUDIO_DRIVER='dummy',FREEJ_TEST_STATS_CLOCK='step',
            FREEJ_TEST_PACING_CLOCK='step',FREEJ_DRAWING_COUNTS=str(here/'counts.json'),FREEJ_DRAWING_WORK=str(here/'work.json'))
        for key in ['FREEJ_DRAWING_WIDTH','FREEJ_DRAWING_HEIGHT','FREEJ_DRAWING_FAIL_AT','FREEJ_DRAWING_BAD_ALLOC']:
            env.pop(key,None)
        if history:env['FREEJ_SHOW_CAPTURE']=str(here/'frames.rgba')
        command=[str(binary),'--frame-stats='+str(here/'stats.jsonl'),'-j',str(here/'show.js')]
        p=subprocess.run(command,cwd=here,env=env,capture_output=True,timeout=20)
        (here/'stdout.log').write_bytes(p.stdout);(here/'stderr.log').write_bytes(p.stderr)
        result=dict(case=name,command=command,exit=p.returncode)
        results.append(result);(root/'results.json').write_text(json.dumps(results,indent=2)+'\n')
        assert p.returncode==0,(name,here/'stderr.log')
        lines=p.stdout.splitlines();assert len(lines)==4 and lines[-1]==('PASS '+name).encode()
        result['snapshot_sha256']=[hashlib.sha256(x).hexdigest() for x in lines[:3]]
        records=[json.loads(line) for line in (here/'stats.jsonl').read_text().splitlines()]
        # Both immediate and atomic drawing must time each native command once.
        # Each gradient has a begin, three stops and a use. Each layer also
        # issues one initial clear before the six draws.
        commands=[r['stage'] for r in records if r['type']=='span']
        expected=(30,14) if name=='linear-gradient' else (60,56)
        assert (commands.count('gradient'),commands.count('raster'))==expected,name
        spans=[r for r in records if r['type']=='span' and r['stage']=='conversion']
        result['conversion']=dict(calls=len(spans),bytes=sum(r['counts']['bytes'] or 0 for r in spans),
            allocations=sum(r['counts']['allocations'] or 0 for r in spans))
        assert result['conversion']==dict(calls=7,bytes=4004,allocations=2),result
        result['copies']=json.loads((here/'counts.json').read_text())
        result['work']=json.loads((here/'work.json').read_text())
        assert result['copies']==dict(allocations=5,failed_allocations=0,copies=0,copy_bytes=0),result
        assert result['work']['live_bytes']==0 and result['work']['peak_bytes']==1716,result
        assert result['work']['fills']==(6 if name=='linear-gradient' else 18),result
        assert result['work']['strokes']==(0 if name=='linear-gradient' else 6),result
        assert result['work']['radial_gradients']==(0 if name=='linear-gradient' else 12),result
        assert result['work']['linear_gradients']==(6 if name=='linear-gradient' else 0),result
        if history:
            raw=(here/'frames.rgba').read_bytes();assert len(raw)==6*572
            assert raw[:572]!=raw[572:1144], 'history negative control did not distinguish clearing'
            result['history_sha256']=hashlib.sha256(raw).hexdigest()
        print('PASS',name,json.dumps(result['conversion'],sort_keys=True),flush=True)
    (root/'results.json').write_text(json.dumps(results,indent=2)+'\n')
    print(json.dumps(dict(passed=len(results),failed=0,skipped=0,results=str(root/'results.json'))))


if __name__=='__main__':main()
