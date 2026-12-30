"""Production JS graph partition, actual resident textures and transfer counters."""
import datetime
import hashlib
import json
import os
from pathlib import Path
import select
import shutil
import subprocess
import struct
import sys
import tempfile
from procedural import validate as validate_procedural
from convolution import KERNELS, oracle as convolution_oracle
from glow import CONTROLS as GLOW_CONTROLS, oracle as glow_oracle

cli, helper, output = map(lambda s: Path(s).resolve(),sys.argv[1:4])
output.mkdir(parents=True,exist_ok=True)
parent=output;output=Path(tempfile.mkdtemp(prefix='run-',dir=parent))
(parent/'latest.json').write_text(json.dumps({'path':str(output)})+'\n')
mode=sys.argv[4] if len(sys.argv)>4 else 'vulkan'
env=dict(os.environ,SDL_VIDEODRIVER='x11',SDL_AUDIODRIVER='dummy',MESA_SHADER_CACHE_DISABLE='true')
forced=env.get('FREEJ_GPU_TEST_ICD')
if forced: env.update(VK_DRIVER_FILES=forced,VK_ICD_FILENAMES=forced)
server=None;r=None
if mode=='vulkan':
    r,w=os.pipe()
    with (output/'xvfb.log').open('wb') as log:
        server=subprocess.Popen(['Xvfb','-displayfd',str(w),'-screen','0','800x600x24','-nolisten','tcp','-ac'],pass_fds=(w,),stdout=log,stderr=log)
    os.close(w)
else:env['SDL_VIDEODRIVER']='dummy'
try:
    if r is not None:
        if not select.select([r],[],[],10)[0]: raise RuntimeError('Xvfb readiness')
        env['DISPLAY']=':'+os.read(r,32).decode().strip()
    script=output/'show.js'
    script.write_text('try { include('+json.dumps(str(helper))+');\n'+Path(__file__).with_suffix('.js').read_text()+
                     '\n} catch(e) {echo("GRAPH_ERROR:"+String(e)); quit();}\n')
    effects=len(sys.argv)<6 or sys.argv[5]=='1'
    fixture=Path(sys.argv[6]).resolve() if len(sys.argv)>6 and sys.argv[6]!='builtin' else None
    home=output/'home';(home/'.freej/plugins').mkdir(parents=True,exist_ok=True)
    if fixture:shutil.copy2(fixture,home/'.freej/plugins/graph-fixture.so')
    env['HOME']=str(home)
    def native_run(label,argv,timeout=120):
        start=datetime.datetime.now(datetime.timezone.utc).isoformat()
        p=subprocess.run(argv,cwd=output,env=env,capture_output=True,timeout=timeout)
        (output/(label+'.stdout')).write_bytes(p.stdout);(output/(label+'.stderr')).write_bytes(p.stderr)
        (output/(label+'-run.json')).write_text(json.dumps(dict(command=argv,cwd=str(output),exit=p.returncode,
            observedAt=start,completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),
            stdoutSha256=hashlib.sha256(p.stdout).hexdigest(),stderrSha256=hashlib.sha256(p.stderr).hexdigest()),indent=2)+'\n')
        return p

    captures={}
    lanes=[('off','off')]+([('vulkan','vulkan'),('unfused','vulkan')] if mode=='vulkan' and effects
                           else [('vulkan','vulkan')] if mode=='vulkan' else [])
    for lane,selected in lanes:
        tracefile=output/(lane+'-plugin.trace');env['FREEJ_EFFECT_TRACE']=str(tracefile)
        env['FREEJ_GPU_DISABLE_FUSION']='1' if lane=='unfused' else '0'
        command=[str(cli),'--gpu',selected,'-c','-s','32x16','-j',str(script)]
        start=datetime.datetime.now(datetime.timezone.utc).isoformat()
        p=subprocess.run(command,cwd=output,env=env,capture_output=True,timeout=120)
        (output/(lane+'.stdout')).write_bytes(p.stdout);(output/(lane+'.stderr')).write_bytes(p.stderr)
        (output/(lane+'-run.json')).write_text(json.dumps(dict(command=command,cwd=str(output),exit=p.returncode,observedAt=start,
            disableFusion=env['FREEJ_GPU_DISABLE_FUSION'],
            completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),stdoutSha256=hashlib.sha256(p.stdout).hexdigest()),indent=2)+'\n')
        rows=[json.loads(line[6:]) for line in p.stdout.splitlines() if line.startswith(b'GRAPH:')]
        assert p.returncode==1 and len(rows)==1,(p.returncode,p.stdout[-1500:])
        data=rows[0];captures[lane]=data
        (output/(lane+'-trace.json')).write_text(json.dumps(data,indent=2)+'\n')
        byname={row['name']:row for row in data['rows']}
        eight,nine=(byname[f'chain-{length}']['frame']['pixels'] for length in (8,9))
        assert len(set(eight))>1 and len(set(nine))>1,(lane,'color chains must retain varied pixels')
        assert eight!=nine,(lane,'the ninth operation must change graph pixels')
        keyed,unkeyed=(byname[name]['frame']['pixels'] for name in ('chain-key','chain-no-key'))
        alpha=[(p>>24,q>>24) for p,q in zip(keyed,unkeyed)]
        assert any(p<q for p,q in alpha),(lane,'key must reduce alpha')
        assert any(p==q and q>0 for p,q in alpha),(lane,'key must retain some covered pixels')
        assert all(p<=q for p,q in alpha),(lane,'key must never increase alpha')
        assert [p&0xffffff for p in keyed]==[p&0xffffff for p in unkeyed],(lane,'key must preserve hidden RGB')
        if effects:
            for name,counts in {
                'chain-1':(2,2,2), 'chain-3':(2,4,4),
                'chain-8':(2,9,9), 'chain-9':(3,10,10),
                'chain-key':(4,8,8), 'chain-no-key':(2,7,7), 'chain-plugin':(3,7,7),
                'chain-fork':(5,9,9), 'chain-repeat':(3,4,4),
            }.items():
                for kind in ('render','sample'):
                    trace=byname[name][kind]
                    draws=counts[1 if lane=='unfused' else 0] if selected=='vulkan' else 0
                    assert trace.get('draws',0)==draws,(lane,name,kind,trace)
                    assert trace['gpuNodes']==(counts[2] if selected=='vulkan' else 0),(lane,name,kind,trace)
                    assert trace['pluginCalls']==int(name=='chain-plugin'),(lane,name,kind,trace)
                    assert trace['planned']==trace['steps'],(lane,name,kind,trace)
                    if selected=='vulkan':
                        assert trace['downloads']==int(kind=='sample')+int(name=='chain-plugin'),(lane,name,kind,trace)
        assert {'all-native','all-plugin','plugin-gpu','gpu-plugin-gpu','diamond','mixer2','mixer3','cpu-diamond','screen-source','shared-plugin'}<=byname.keys()
        assert byname['diamond']['calls']==2
        assert byname['large-clock']['sample']['pluginCalls']==1
        if fixture: assert byname['large-clock']['frame']['pixels'][-2:]==list(struct.unpack('<2I',struct.pack('<d',1e12)))
        expected={'invert':(2,0,0),'sobel':(2,0,0),'all-native':(4,0,0),'convolution':(2,0,0),'glow':(2,0,0),'all-plugin':(0,0,0),'plugin-gpu':(2,1,0),
                  'gpu-plugin-gpu':(4,1,1),'diamond':(5,0,0),'mixer2':(3,0,0),
                  'mixer3':(4,0,0),'cpu-diamond':(3,2,1),'screen-source':(1,1,0),'shared-plugin':(3,1,1)}
        ordered={'invert':'GG','sobel':'GG','all-native':'GGGG','convolution':'GG','glow':'GG','all-plugin':'CCCC','plugin-gpu':'CCCGG','gpu-plugin-gpu':'GGCCGG',
                 'diamond':'GGGGG','mixer2':'GGG','mixer3':'GGGG','cpu-diamond':'GGCCCG','screen-source':'CG','shared-plugin':'GGCCG'}
        sampled={'invert':(2,0,1),'sobel':(2,0,1),'all-native':(4,0,1),'convolution':(2,0,1),'glow':(2,0,1),'all-plugin':(0,0,0),'plugin-gpu':(2,1,1),
                 'gpu-plugin-gpu':(4,1,2),'diamond':(5,0,1),'mixer2':(3,0,1),
                 'mixer3':(4,0,1),'cpu-diamond':(2,0,1),'screen-source':(0,0,0),'shared-plugin':(2,0,1)}
        if data['builtin']:
            expected['plugin-mixer3']=(2,1,0);ordered['plugin-mixer3']='CCCCGG';sampled['plugin-mixer3']=(2,1,1)
        input_pixels=[((x+125+48)&255,(y+125+32)&255,((x//8+y//8+125+16)&1)*255,64)
                      for y in range(16) for x in range(32)]
        kernel_pixels=convolution_oracle(input_pixels,32,16,*KERNELS[3])
        expected_kernel=[(a<<24)|(r<<16)|(g<<8)|b
                         for r,g,b,a in zip(*[iter(kernel_pixels)]*4)]
        assert byname['convolution']['frame']['pixels']==expected_kernel,'convolution graph oracle'
        glow_pixels=glow_oracle(input_pixels,32,16,GLOW_CONTROLS[4])
        expected_glow=[(a<<24)|(r<<16)|(g<<8)|b for r,g,b,a in zip(*[iter(glow_pixels)]*4)]
        assert byname['glow']['frame']['pixels']==expected_glow,'glow graph oracle'
        assert byname['invert']['frame']['pixels']==[
            ((255-r)<<16)|((255-g)<<8)|(255-b) for r,g,b,_ in input_pixels],'inverted hidden RGB'
        sobel=[]
        for y in range(16):
            for x in range(32):
                position=y*32+x
                rgb=input_pixels[position][:3]
                if 0<x<31 and 0<y<15:
                    rgb=[]
                    for lane in range(3):
                        gx=gy=0
                        for dy in (-1,0,1):
                            for dx in (-1,0,1):
                                value=input_pixels[position+dy*32+dx][lane]
                                gx+=value*dx*(2-abs(dy))
                                gy+=value*dy*(2-abs(dx))
                        rgb.append(min(255,abs(gx)+abs(gy)))
                sobel.append((rgb[0]<<16)|(rgb[1]<<8)|rgb[2])
        assert byname['sobel']['frame']['pixels']==sobel,'Sobel RGB, alpha and copied-border oracle'
        for name,(gpu,uploads,downloads) in expected.items():
            row=byname[name];t=row['render'];on=selected=='vulkan' and effects
            for kind,counts in [('render',(gpu,uploads,downloads)),('sample',sampled[name])]:
                part=row[kind];want=counts if on else (0,0,0)
                transition_only=selected=='vulkan' and not effects and name in ('shared-plugin','cpu-diamond') and kind=='render'
                if transition_only:want=(1,2 if name=='cpu-diamond' else 1,0)
                assert (part['gpuNodes'],part['uploads'],part['downloads'])==want,(name,kind,part)
                assert (part['uploadBytes'],part['downloadBytes'])==(want[1]*2048,want[2]*2048),(name,kind,part)
                if name in ('convolution','invert','sobel'): assert part.get('draws',0)==(2 if on else 0),(name,kind,part)
                if name=='glow': assert part.get('draws',0)==(5 if on else 0),(name,kind,part)
                modes=ordered[name]
                if kind=='sample' and name=='screen-source':modes='CC'
                if kind=='sample' and name=='shared-plugin':modes='GGCCC'
                if kind=='sample' and name=='cpu-diamond':modes='GGCCCC'
                if not on:modes='C'*len(modes)
                if transition_only:modes='C'*(len(modes)-1)+'G'
                assert ''.join(s['mode'][0].upper() for s in part['steps'])==modes,(name,kind,part)
                assert part['planned']==part['steps'],(name,kind,'plan/execution mismatch')
            expected_plugins=2 if name in ('all-plugin','cpu-diamond') else int(name in ('plugin-gpu','gpu-plugin-gpu','shared-plugin','plugin-mixer3'))
            assert t['pluginCalls']==expected_plugins and row['sample']['pluginCalls']==expected_plugins,(name,t)
            assert len({s['node'] for s in t['steps']})==len(t['steps']),(name,'node replay')
        if fixture:
            updates=tracefile.read_text().splitlines().count('transition-fixture update2')
            wanted=sum(row[k]['pluginCalls'] for row in data['rows'] for k in ('render','sample') if k in row)
            assert updates==wanted,(updates,wanted)
    env['FREEJ_GPU_DISABLE_FUSION']='0'
    # Invalid late geometry is rejected before the first native plugin update.
    invalid=output/'preflight.js'
    invalid.write_text('try { include('+json.dumps(str(helper))+');\n'+
        'var rows=Picture.catalog().effects;var builtin=rows.some(function(e){return e.id==="builtin:xfade0r";});\n'+
        'var id=builtin?"builtin:xfade0r":rows.filter(function(e){return e.display_name==="Transition_fixture";})[0].id;\n'+
        'var a=Picture.native("native:source",[],{width:32,height:16});var p=Picture.mix(id,[a,a],{});\n'+
        'var b=Picture.native("native:source",[],{width:17,height:9});var root=Picture.native("native:crossfade",[p,b],{});\n'+
        'try{root.sample(0);throw new Error("accepted bad geometry");}catch(e){if(String(e).indexOf("identical geometry")<0)throw e;}\n'+
        'echo("PREFLIGHT:ok");quit();}catch(e){echo("GRAPH_ERROR:"+String(e));quit();}\n')
    env['FREEJ_EFFECT_TRACE']=str(output/'preflight-plugin.trace')
    command=[str(cli),'--gpu',mode,'-c','-s','32x16','-j',str(invalid)]
    start=datetime.datetime.now(datetime.timezone.utc).isoformat();p=subprocess.run(command,cwd=output,env=env,capture_output=True,timeout=60)
    (output/'preflight.stdout').write_bytes(p.stdout);(output/'preflight.stderr').write_bytes(p.stderr)
    (output/'preflight-run.json').write_text(json.dumps(dict(command=command,cwd=str(output),exit=p.returncode,observedAt=start,
        completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat()),indent=2)+'\n')
    assert p.returncode==1 and b'PREFLIGHT:ok' in p.stdout,(p.returncode,p.stdout[-1500:])
    if fixture: assert 'transition-fixture update2' not in (output/'preflight-plugin.trace').read_text()
    if mode=='vulkan' and effects:
        env['FREEJ_EFFECT_TRACE']=str(output/'steady-plugin.trace')
        steady=output/'steady.js'
        steady.write_text('try { include('+json.dumps(str(helper))+');\n'+
            'function src(w,h){return Picture.native("native:source",[],{width:w,height:h,seed:0x00102030});}\n'+
            'var calls=0,large=Picture.native("native:contrast",[Picture.native("native:brightness",[src(1920,1080)],{amount:function(){calls++;return .1;}})],{amount:1.2});\n'+
            'var tiny=Picture.native("native:brightness",[src(8,8)],{amount:0}),rows=[],output=new Screen();\n'+
            'for(var i=0;i<6;i++){large.render(output,i*.125);var t=picture_trace();var frame=tiny.sample(i*.125);rows.push({trace:t,pixel:frame.pixels[0]});}\n'+
            'echo("STEADY:"+JSON.stringify({calls:calls,rows:rows}));quit();}catch(e){echo("GRAPH_ERROR:"+String(e));quit();}\n')
        command=[str(cli),'--gpu','vulkan','-c','-s','1920x1080','-j',str(steady)]
        start=datetime.datetime.now(datetime.timezone.utc).isoformat();p=subprocess.run(command,cwd=output,env=env,capture_output=True,timeout=90)
        (output/'steady.stdout').write_bytes(p.stdout);(output/'steady.stderr').write_bytes(p.stderr)
        (output/'steady-run.json').write_text(json.dumps(dict(command=command,cwd=str(output),exit=p.returncode,observedAt=start,
            completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat()),indent=2)+'\n')
        rows=[json.loads(line[7:]) for line in p.stdout.splitlines() if line.startswith(b'STEADY:')]
        assert p.returncode==1 and len(rows)==1 and rows[0]['calls']==6 and len(rows[0]['rows'])==6,(p.returncode,p.stdout[-1500:])
        for i,row in enumerate(rows[0]['rows']):
            t=row['trace'];assert t['gpuNodes']==3 and t['uploads']==0 and t['downloads']==0,t
            phase=(i*125)%256
            assert row['pixel']==(((phase+48)%256)<<16)|(((phase+32)%256)<<8)|(((phase+16)%2)*255)
        (output/'steady-trace.json').write_text(json.dumps(rows[0],indent=2)+'\n')
        budget=output/'budget.js'
        budget.write_text('try { include('+json.dumps(str(helper))+');\n'+
            'var rows=Picture.catalog().effects,builtin=rows.some(function(e){return e.id==="builtin:xfade0r";});\n'+
            'var id=builtin?"builtin:xfade0r":rows.filter(function(e){return e.display_name==="Transition_fixture";})[0].id;\n'+
            'var a=Picture.native("native:source",[],{width:1024,height:1024}),p=Picture.mix(id,[a,a],builtin?{p1:.5}:{}),root=p;\n'+
            'for(var i=0;i<17;i++)root=Picture.native("native:chroma-key",[root],{threshold:0});\n'+
            'var output=new Screen();root.render(output,0);var reused=picture_trace();\n'+
            'Picture.native("native:brightness",[a],{amount:0}).render(output,0);\n'+
            'echo("BUDGET:"+JSON.stringify({reused:reused,recovered:picture_trace()}));quit();\n'+
            '}catch(e){echo("GRAPH_ERROR:"+String(e));quit();}\n')
        env['FREEJ_EFFECT_TRACE']=str(output/'budget-plugin.trace')
        command=[str(cli),'--gpu','vulkan','-c','-s','1024x1024','-j',str(budget)]
        start=datetime.datetime.now(datetime.timezone.utc).isoformat();p=subprocess.run(command,cwd=output,env=env,capture_output=True,timeout=90)
        (output/'budget.stdout').write_bytes(p.stdout);(output/'budget.stderr').write_bytes(p.stderr)
        (output/'budget-run.json').write_text(json.dumps(dict(command=command,cwd=str(output),exit=p.returncode,observedAt=start,
            completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat()),indent=2)+'\n')
        rows=[json.loads(line[7:]) for line in p.stdout.splitlines() if line.startswith(b'BUDGET:')]
        assert p.returncode==1 and len(rows)==1,(p.returncode,p.stdout[-1500:])
        reused,recovered=rows[0]['reused'],rows[0]['recovered']
        assert reused['reason']=='gpu' and reused['gpuNodes']==17 and reused['pluginCalls']==1,reused
        assert reused['targetSlots']==2 and reused['targetBytes']==2*1024*1024*4,reused
        assert recovered['gpuNodes']==2 and recovered['uploads']==0 and recovered['downloads']==0,recovered
        if fixture: assert (output/'budget-plugin.trace').read_text().splitlines().count('transition-fixture update2')==1
        (output/'budget-trace.json').write_text(json.dumps(rows[0],indent=2)+'\n')
    cpu={r['name']:r['frame'] for r in captures['off']['rows']}
    for lane in captures.keys()-{'off'}:
        for row in captures[lane]['rows']:
            assert row['frame']==cpu[row['name']],(lane,row['name'],'CPU/GPU pixels differ')
    if mode=='vulkan' and effects:
        sources=output/'sources.js'
        sources.write_text('try { include('+json.dumps(str(helper))+');\n'+
                           Path(__file__).with_name('graph_sources.js').read_text()+
                           '\n} catch(e) {echo("GRAPH_ERROR:"+String(e)); quit();}\n')
        env['FREEJ_EFFECT_TRACE']=str(output/'frozen-source-plugin.trace')
        p=native_run('frozen-sources',[str(cli),'--gpu','vulkan','-c','-s','32x16','-j',str(sources)])
        rows=[json.loads(line[8:]) for line in p.stdout.splitlines() if line.startswith(b'SOURCES:')]
        assert p.returncode==1 and len(rows)==1 and len(rows[0])==11,(p.returncode,p.stdout[-1000:])
        source_rows,=rows
        assert [row['trace']['uploads'] for row in source_rows]==[1,0,1,0,0,0,0,0,1,0,0],source_rows
        assert all(row['trace']['gpuNodes']==2 and row['trace']['pluginCalls']==0 for row in source_rows),source_rows
        # Publishing a new vector generation can drive the live canvas and
        # allocate history targets. Check source storage separately in the driver.
        (output/'frozen-source-trace.json').write_text(json.dumps(source_rows,indent=2)+'\n')
    procedural = output/'procedural.js'
    procedural.write_text('try { include(' + json.dumps(str(helper)) + ');\n' +
                          Path(__file__).with_name('procedural.js').read_text() +
                          '\n} catch(e) {echo("GRAPH_ERROR:"+String(e)); quit();}\n')
    last_procedural = None
    for selected in (lane for lane in captures if lane!='unfused'):
        label = 'procedural-' + selected
        p = native_run(label, [str(cli), '--gpu', selected, '-c', '-s', '32x16', '-j', str(procedural)])
        assert p.returncode == 1, (label, p.returncode)
        last_procedural = validate_procedural(p.stdout, effects and selected == 'vulkan', output, label)
    driver=env.get('FREEJ_GPU_GRAPH_DRIVER')
    if driver and mode=='vulkan':
        env['FREEJ_EFFECT_TRACE']=str(output/'native-plugin.trace')
        p=native_run('native',[driver,str(script),str(output/'presented.argb'),'normal'])
        assert p.returncode==0,(p.returncode,p.stdout[-1500:],p.stderr[-1000:])
        last=next(row for row in captures['off']['rows'] if row['name']=='shared-plugin')['frame']['pixels']
        assert (output/'presented.argb').read_bytes()==struct.pack('<512I',*last),'actual committed GPU target differs'
        if effects:
            target = output/'procedural-presented.argb'
            p = native_run('procedural-native', [driver, str(procedural), str(target), 'normal'])
            assert p.returncode == 0, (p.returncode, p.stdout[-500:], p.stderr[-500:])
            assert target.read_bytes() == struct.pack('<512I', *last_procedural), 'committed procedural target differs'
            validate_procedural(p.stdout, True, output, 'procedural-native')
            late_cases = [
                ('late', 'native:sobel', {}, 'native:invert', {}),
                ('late-fused', 'native:brightness', {'amount': .1}, 'native:contrast', {'amount': 1.2}),
            ]
            for label, earlier, early_controls, failed, fail_controls in late_cases:
                late = output/(label+'.js')
                late.write_text('try { include('+json.dumps(str(helper))+');\n'+
                    'var rows=Picture.catalog().effects; var builtin=rows.some(function(e){return e.id==="builtin:xfade0r";});\n'+
                    'var id=builtin?"builtin:xfade0r":rows.filter(function(e){return e.display_name==="Transition_fixture";})[0].id;\n'+
                    'var a=Picture.native("native:source",[],{width:32,height:16});\n'+
                    f'var up=Picture.native("{earlier}",[a],{json.dumps(early_controls)});\n'+
                    'var plugin=Picture.mix(id,[up,a],builtin?{p1:.5}:{});\n'+
                    f'var first=Picture.native("{failed}",[plugin],{json.dumps(fail_controls)});\n'+
                    'var out=Picture.native("native:saturation",[first],{amount:.5});\n'+
                    'try {out.render(new Screen(),.125);throw new Error("accepted late failure");}\n'+
                    'catch(e) {if(String(e).indexOf("GPU submission failed")<0)throw e;}\n'+
                    'echo("LATE:"+JSON.stringify(picture_trace())); quit();\n'+
                    '} catch(e) {echo("GRAPH_ERROR:"+String(e));quit();}\n')
                tracefile=output/(label+'-plugin.trace');env['FREEJ_EFFECT_TRACE']=str(tracefile)
                p=native_run(label,[driver,str(late),str(output/(label+'.argb')),'late'],60)
                assert p.returncode==0,(label,p.returncode,p.stdout[-1500:],p.stderr[-1000:])
                rows=[json.loads(line[5:]) for line in p.stdout.splitlines() if line.startswith(b'LATE:')]
                assert len(rows)==1,(label,rows)
                trace=rows[0]
                assert (trace['reason'],trace['pluginCalls'],trace['gpuNodes'])==('failed-no-replay',1,2),(label,trace)
                assert trace['failedId']==failed and trace['steps'][1]['id']==earlier,(label,trace)
                assert [step['node'] for step in trace['steps']]==[0,1,2],(label,trace)
                assert trace['planned'][3:]==[{'id':failed,'node':3,'mode':'gpu'},
                                              {'id':'native:saturation','node':4,'mode':'gpu'}],(label,trace)
                if fixture: assert tracefile.read_text().splitlines().count('transition-fixture update2')==1
                (output/(label+'-trace.json')).write_text(json.dumps(trace,indent=2)+'\n')
        for selected in ('worker','guard'):
            probe=output/(selected+'.js')
            probe.write_text('try { include('+json.dumps(str(helper))+');\n'+
                'var calls=0,a=Picture.native("native:source",[],{width:32,height:16,seed:0x40102030});\n'+
                'var b=Picture.native("native:brightness",[a],{amount:function(){calls++;return .1;}});\n'+
                ('var frame=b.sample(.125);echo("WORKER:"+JSON.stringify({trace:picture_trace(),frame:frame,calls:calls}));\n' if selected=='worker' else
                 'try {b.sample(.125);throw new Error("accepted locked graph");}catch(e){if(String(e).indexOf("surface is locked")<0)throw e;} echo("GUARD:ok");\n')+
                'quit();}catch(e){echo("GRAPH_ERROR:"+String(e));quit();}\n')
            env['FREEJ_EFFECT_TRACE']=str(output/(selected+'-plugin.trace'))
            p=native_run(selected,[driver,str(probe),str(output/(selected+'.argb')),selected],60)
            assert p.returncode==0,(selected,p.returncode,p.stdout[-1500:],p.stderr[-1000:])
            if selected=='guard':assert b'GUARD:ok' in p.stdout,p.stdout
            else:
                rows=[json.loads(line[7:]) for line in p.stdout.splitlines() if line.startswith(b'WORKER:')]
                assert len(rows)==1 and rows[0]['calls']==1 and rows[0]['trace']['reason']=='cpu-owner' and rows[0]['trace']['gpuNodes']==0,rows
                assert rows[0]['frame']['pixels'][0]==0x40c7b7ff
    print('PASS production graph: partitions, once-only callbacks/plugins, exact CPU/GPU pixels, real transfers',mode,'artifacts',output)
finally:
    if r is not None:os.close(r)
    if server is not None:server.terminate();server.wait(timeout=10)
