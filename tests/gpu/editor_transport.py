"""Production transport, immutable fallback and nonblocking SDL fault barriers."""
import copy
import ctypes as C
from array import array
import gzip,hashlib,json,os,re,select,struct,subprocess,sys,tempfile,time,wave
import importlib.util
from pathlib import Path
sys.path.insert(0,str(Path(__file__).parents[1]/'editor'))
from test_play import await_marker,await_title,capture_window,key,owned,playback_environment,x11,xlib
from editor_overlay_fixture import titles
cli,driver,barrier,parent=map(lambda p:Path(p).resolve(),sys.argv[1:5])
parent.mkdir(parents=True,exist_ok=True);root=Path(tempfile.mkdtemp(prefix='run-',dir=parent))
(parent/'latest.json').write_text(json.dumps(dict(path=str(root))))
q=lambda n,d=1:dict(num=n,den=d)
env=dict(os.environ,SDL_VIDEO_DRIVER='x11',SDL_RENDER_DRIVER='software',MESA_SHADER_CACHE_DISABLE='true')
if env.get('FREEJ_GPU_TEST_ICD'):env.update(VK_DRIVER_FILES=env['FREEJ_GPU_TEST_ICD'],VK_ICD_FILENAMES=env['FREEJ_GPU_TEST_ICD'])
ffenv=env.copy();ffenv.pop('LD_LIBRARY_PATH',None)
rgb=bytes(v%256 for n in range(50) for y in range(24)for x in range(32)for v in (x*7+y*13+n*3,y*11+x*3+n,231-x*5-y*2+n*5))
subprocess.run(['ffmpeg','-v','error','-f','rawvideo','-pix_fmt','rgb24','-s','32x24','-framerate','25','-i','-',
                '-c:v','rawvideo','-threads','1',str(root/'source.mov')],input=rgb,env=ffenv,check=True)
sound=[v for n in range(96000)for v in (1000+n%97,-2000-n%89)]
with wave.open(str(root/'sound.wav'),'wb') as audio:
    audio.setparams((2,2,48000,0,'NONE','not compressed'));audio.writeframes(struct.pack('<'+'h'*len(sound),*sound))
base=dict(format='freej-edit',version=2,id='transport',revision=137,
 assets=[dict(id='v',path='source.mov'),dict(id='a',path='sound.wav')],
 tracks=[dict(id='picture',kind='video'),dict(id='sound',kind='audio')],
 clips=[dict(id='clip',asset='v',track='picture',stream=0,at=q(0),range=dict(unit='frames',start=0,end=50),
  fade_in=q(0),fade_out=q(0),transform=dict(fit='fit',rotation=0,crop=None)),
 dict(id='audio-clip',asset='a',track='sound',stream=0,at=q(0),range=dict(unit='time',start=q(0),end=q(2)),fade_in=q(0),fade_out=q(0),transform=None)],
 default_layout='Review',layouts=[dict(id='Review',canvas=dict(width=320,height=180)),dict(id='Portrait',canvas=dict(width=180,height=320))],
 cadence=q(25),audio=dict(sample_rate=48000,channels=2))
comparisons=[];positions=[];markers_seen=[]
def shot(d,win,p,case,state,pairs,w,h,scale):
    reference=pairs.get('off',{}).get(state);path=root/(case+'-'+state+'.png')
    if reference is not None:
        area=int(h/scale)-72
        region=(8,area-34,160,34)if state in('invalid','reloaded','cpu-fallback')else(12,area+31,260,12)
        marker=tuple(int(value*scale)for value in region)
        record=await_marker(d,p,win,reference,marker,path)
        markers_seen.append(dict(capture=path.name,**record));(root/'markers.json').write_text(json.dumps(markers_seen,indent=2))
    return capture_window(d,win,path)
def rows(path):return [json.loads(x)for x in path.read_text().splitlines()]if path.exists()else []
def until(predicate,process):
    deadline=time.monotonic()+10
    while not predicate():
        assert process.poll() is None and time.monotonic()<deadline,'barrier or result did not settle'
        time.sleep(.005)
def frame_title(n):return f'Sequence 00:00:{n//25:02d}.{n%25*40:03d}'
def acknowledged(d,win,p,trace,symbol,keycode):
    before=sum(x['event']=='review_key_up'and x['key']==keycode for x in rows(trace))
    key(d,win,symbol)
    until(lambda:sum(x['event']=='review_key_up'and x['key']==keycode for x in rows(trace))>before,p)
def resize(d,win,w,h,p,source='clip'):
    d.x.XMoveResizeWindow.argtypes=[C.c_void_p,C.c_ulong,C.c_int,C.c_int,C.c_uint,C.c_uint]
    d.x.XMoveResizeWindow(d.ptr,win,0,0,w,h);d.x.XSync(C.c_void_p(d.ptr),0)
    key(d,win,ord('n'));await_title(d,p,'Add note');key(d,win,0xff1b)
    await_title(d,p,'Review | '+frame_title(0)+' | '+source+' source 00:00:00.000 | Paused',exact=True)
with x11(root,env,screen='8600x1440x24') as name:
    probe=subprocess.run([str(cli),'--gpu=vulkan','--gpu-info'],env=dict(env,DISPLAY=name),capture_output=True,timeout=30)
    (root/'device-probe.log').write_bytes(probe.stdout+probe.stderr)
    if probe.returncode and not env.get('FREEJ_GPU_TEST_ICD'):
        print('Vulkan runtime unavailable; explicit ICD required to qualify review transport');sys.exit(77)
    assert probe.returncode==0,(probe.returncode,probe.stderr[-500:])
    display=xlib['Display'](name)
    try:
        plugin_home=root/'hybrid-home'
        plugins=plugin_home/'.freej/plugins';plugins.mkdir(parents=True)
        spec=importlib.util.spec_from_file_location('fixture',Path(__file__).parents[1]/'show-replay/test-effects.py')
        fixture=importlib.util.module_from_spec(spec);spec.loader.exec_module(fixture)
        fixture.build_fixture(plugins,'hybrid-temporal','Hybrid temporal',0,0,['-DTEMPORAL=1','-DHYBRID_TEMPORAL'])
        catalog=json.loads(subprocess.check_output([str(cli),'edit','capabilities','--json'],
            env=dict(env,DISPLAY=name,HOME=str(plugin_home),FREEJ_EFFECT_TRACE=str(root/'hybrid-catalog.trace'))))
        temporal=next(item for item in catalog['effects'] if item['display_name']=='Hybrid temporal')
        hybrid=copy.deepcopy(base)
        hybrid['layouts'][0]['canvas']['height']=184
        hybrid['layouts'][1]['canvas']['width']=184
        hybrid['tracks'].insert(1,dict(id='overlay',kind='video'))
        overlay=copy.deepcopy(base['clips'][0]);overlay.update(id='temporal-overlay',track='overlay')
        overlay['transform']['controls']=dict(scale=dict(value=.65,interpolation='hold',keys=[]),
                                              x=dict(value=11,interpolation='hold',keys=[]))
        overlay['effects']=[dict(id='temporal-effect',plugin=temporal['id'],bypass=False,parameters={})]
        hybrid['clips'].insert(1,overlay)
        for w,h in ((1280,720),(720,1280)):
            for scale in (1,1.5):
                pairs={}
                for mode in ('off','vulkan'):
                    case=f'{w}x{h}-{scale}-{mode}';project=root/(case+'-project.json');doc=copy.deepcopy(base)
                    project.write_text(json.dumps(doc));control=root/(case+'.control');control.write_text('0')
                    trace=root/(case+'.trace');e=playback_environment(name,root/(case+'.pcm'))
                    e.update(env,DISPLAY=name,FREEJ_TEST_REVIEW_CONTROL=str(control),FREEJ_TEST_SCREEN_TRACE=str(trace))
                    command=[str(cli),'edit','play',str(project),'--gpu',mode,'--font-scale',str(scale),'--pause-at','00:00:00','--timings']
                    with owned(command,root,e,case) as p:
                        win=await_title(display,p,'Paused');resize(display,win,w,h,p);shots={}
                        for n in (1,2):key(display,win,0xff53);await_title(display,p,frame_title(n),'Paused')
                        shots['paused']=shot(display,win,p,case,'paused',pairs,w,h,scale)
                        key(display,win,0xff51);await_title(display,p,frame_title(0),'Paused')
                        key(display,win,ord('l'));await_title(display,p,'Portrait',frame_title(0),'Paused')
                        key(display,win,ord('n'));await_title(display,p,'Add note')
                        for c in 'timing':key(display,win,ord(c))
                        key(display,win,0xff0d);await_title(display,p,'Saved note-1')
                        key(display,win,ord('a'));await_title(display,p,'Confirm approval')
                        key(display,win,0xff0d);await_title(display,p,'Approved Portrait')
                        invalid=copy.deepcopy(doc);invalid['revision']=138;invalid['assets'][0]['path']='absent.mov'
                        project.write_text(json.dumps(invalid));key(display,win,ord('r'));await_title(display,p,'Reload failed','Loaded revision 137')
                        shots['invalid']=shot(display,win,p,case,'invalid',pairs,w,h,scale)
                        doc['revision']=139;project.write_text(json.dumps(doc));key(display,win,ord('r'));await_title(display,p,'Reloaded revision 139')
                        shots['reloaded']=shot(display,win,p,case,'reloaded',pairs,w,h,scale)
                        doc['revision']=140;doc['clips'][0]['transform']['sampling']='lanczos'
                        project.write_text(json.dumps(doc));key(display,win,ord('r'));win=await_title(display,p,'Reloaded revision 140')
                        shots['cpu-fallback']=shot(display,win,p,case,'cpu-fallback',pairs,w,h,scale)
                        key(display,win,ord('q'));assert p.wait(timeout=5)==0
                    note=json.loads(project.with_name(project.name+'.notes.json').read_text())
                    positions.append(dict(case=case,sidecar=note))
                    pairs[mode]=shots
                for mode in ('off','vulkan'):
                    case=f'failed-{w}x{h}-{scale}-{mode}';project=root/(case+'-project.json');project.write_text(json.dumps(hybrid))
                    control=root/(case+'.control');control.write_text('0');trace=root/(case+'.trace')
                    callbacks=root/(case+'.effects')
                    e=playback_environment(name,root/(case+'.pcm'));e.update(env,DISPLAY=name,HOME=str(plugin_home),
                        FREEJ_EFFECT_TRACE=str(callbacks),FREEJ_TEST_REVIEW_CONTROL=str(control),FREEJ_TEST_SCREEN_TRACE=str(trace))
                    executable=driver if mode=='vulkan'else cli
                    with owned([str(executable),'edit','play',str(project),'--gpu',mode,'--font-scale',str(scale),'--pause-at','00:00:00','--timings'],root,e,case)as p:
                        win=await_title(display,p,'Paused');resize(display,win,w,h,p,'temporal-overlay')
                        for n in (1,2):key(display,win,0xff53);await_title(display,p,frame_title(n),'Paused')
                        pairs[mode]['before-failure']=shot(display,win,p,case,'before-failure',pairs,w,h,scale)
                        if mode=='vulkan':
                            fault='B'if scale==1 else'W'
                            event='gpu_recording_failed'if fault=='B'else'gpu_window_loss'
                            control.write_text(fault);key(display,win,0xff53)
                            until(lambda:any(entry['event']==event for entry in rows(trace)),p)
                            until(lambda:'fallback=review-submit'in(root/(case+'.log')).read_text(),p)
                            win=await_title(display,p,frame_title(3),'Paused');control.write_text('0')
                            reference=pairs['off']['failed'][0];px,py=w//2,h//3
                            earlier=pairs['off']['before-failure'][0]
                            assert earlier[(py*w+px)*3:(py*w+px)*3+3]!=reference[(py*w+px)*3:(py*w+px)*3+3]
                            expected=int.from_bytes(reference[(py*w+px)*3:(py*w+px)*3+3],'big')
                            def recovered_pixel():
                                image=display.x.XGetImage(display.ptr,win,px,py,1,1,C.c_ulong(-1).value,2)
                                assert image
                                try:return display.x.XGetPixel(image,0,0)&0xffffff==expected
                                finally:display.x.XDestroyImage(image)
                            until(recovered_pixel,p)
                            observed=[entry['event'] for entry in rows(trace)]
                            assert 'gpu_presentation' in observed[:observed.index(event)]
                            if fault=='W':assert 'gpu_composition_submitted' in observed[:observed.index(event)]
                        else:
                            key(display,win,0xff53);await_title(display,p,frame_title(3),'Paused')
                        pairs[mode]['failed']=shot(display,win,p,case,'failed',pairs,w,h,scale)
                        key(display,win,0xff53);await_title(display,p,frame_title(4),'Paused')
                        pairs[mode]['recovered']=shot(display,win,p,case,'recovered',pairs,w,h,scale)
                        key(display,win,ord('n'));await_title(display,p,'Add note');key(display,win,ord('x'));key(display,win,0xff0d);await_title(display,p,'Saved note-1')
                        key(display,win,ord('q'));assert p.wait(timeout=5)==0
                    sidecar=json.loads(project.with_name(project.name+'.notes.json').read_text())
                    pos=sidecar['notes'][0]['position'];assert pos['sequence_time']==q(4,25) and pos['revision']['number']==137,pos
                    log=(root/(case+'.log')).read_text()
                    assert re.search(r'picture_frames=10(?: |$)',log),log[-2000:]
                    assert callbacks.read_text().splitlines().count('hybrid-temporal update')==5
                    positions.append(dict(case=case,sidecar=sidecar))
                for state in pairs['off']:
                    a,aw,ah=pairs['off'][state];b,bw,bh=pairs['vulkan'][state]
                    assert (aw,ah)==(bw,bh)==(w,h)
                    error=[abs(x-y)for x,y in zip(a,b)];maximum=max(error)
                    comparisons.append(dict(width=w,height=h,scale=scale,state=state,maximum=maximum,
                        cpu=hashlib.sha256(a).hexdigest(),gpu=hashlib.sha256(b).hexdigest()))
                    (root/'comparisons.json').write_text(json.dumps(comparisons,indent=2))
                    limit=0 if state in ('failed','recovered') else 1
                    assert maximum<=limit,(w,h,scale,state,maximum)
        # Seek and reload an overlapping title at the same tick. The reload
        # keeps its authored ID while changing the raster and its position.
        title_results={}
        for mode in ('off','vulkan'):
            case='overlay-reload-'+mode
            project=root/(case+'.json')
            doc=copy.deepcopy(base);doc['titles']=titles(root)
            project.write_text(json.dumps(doc))
            e=dict(env,DISPLAY=name,SDL_AUDIO_DRIVER='dummy')
            actual={}
            with owned([str(cli),'edit','play',str(project),'--gpu',mode,'--pause-at','00:00:00','--timings'],root,e,case)as p:
                w,h=640,432
                win=await_title(display,p,frame_title(0),'Paused')
                resize(display,win,w,h,p)
                for n in (1,2):key(display,win,0xff53);win=await_title(display,p,frame_title(n),'Paused')
                actual['first']=shot(display,win,p,case,'first',title_results,w,h,1)
                key(display,win,0xff51);win=await_title(display,p,frame_title(0),'Paused')
                for n in (1,2):key(display,win,0xff53);win=await_title(display,p,frame_title(n),'Paused')
                actual['seek']=shot(display,win,p,case,'seek',title_results,w,h,1)
                doc['revision']=138
                doc['titles'][1].update(text='Yx',background='#3266e0df')
                doc['titles'][1]['transform']['x']+=12
                project.write_text(json.dumps(doc))
                key(display,win,ord('r'));win=await_title(display,p,'Reloaded revision 138',frame_title(2),'Paused')
                capture=root/(case+'-reload.png')
                if mode=='vulkan':
                    await_marker(display,p,win,title_results['off']['reload'],(8,10,95,40),capture)
                actual['reload']=capture_window(display,win,capture)
                key(display,win,ord('q'));assert p.wait(timeout=5)==0
            limit=w*3*240
            assert actual['first'][0][:limit]==actual['seek'][0][:limit],case
            assert actual['seek'][0][:limit]!=actual['reload'][0][:limit],case
            if mode=='vulkan':
                log=(root/(case+'.log')).read_text()
                assert 'downloads=0' in log and 'fallback=' not in log, log[-1000:]
                assert all(max(abs(x-y)for x,y in zip(actual[state][0],title_results['off'][state][0]))<=1
                           for state in actual),case
            title_results[mode]=actual
        (root/'overlay-reload.json').write_text(json.dumps({
            mode:{state:hashlib.sha256(image[0]).hexdigest() for state,image in images.items()}
            for mode,images in title_results.items()},indent=2))
        # A real drawable wider than the bounded GPU UI must retain the saved
        # note's timestamp and controls through single-owner CPU fallback.
        wide={};ui_results=[]
        for mode in ('off','vulkan'):
            case='wide-'+mode;project=root/(case+'-project.json');doc=copy.deepcopy(base)
            doc['revision']=139;doc['default_layout']='Portrait';project.write_text(json.dumps(doc))
            e=dict(env,DISPLAY=name,SDL_AUDIO_DRIVER='dummy',LD_PRELOAD=str(barrier))
            with owned([str(cli),'edit','play',str(project),'--gpu','off','--pause-at','00:00:00'],root,e,case+'-note')as p:
                win=await_title(display,p,frame_title(0),'Paused')
                for n in(1,2):key(display,win,0xff53);win=await_title(display,p,frame_title(n),'Paused')
                key(display,win,ord('n'));await_title(display,p,'Add note')
                for c in 'returned':key(display,win,ord(c))
                key(display,win,0xff0d);await_title(display,p,'Saved note-1');key(display,win,ord('q'));assert p.wait(timeout=5)==0
            trace=root/(case+'.trace');e.update(FREEJ_TEST_SCREEN_TRACE=str(trace),FREEJ_TEST_REVIEW_EVENT_TRACE='1')
            with owned([str(cli),'edit','play',str(project),'--note','note-1','--gpu',mode,'--timings'],root,e,case)as p:
                win=await_title(display,p,'Portrait | '+frame_title(2),'note-1','Revision 139');original=display.window_title(win)
                display.x.XMoveResizeWindow(display.ptr,win,0,0,8200,390);display.x.XSync(C.c_void_p(display.ptr),0)
                if mode=='vulkan':
                    until(lambda:'fallback=review-ui'in(root/(case+'.log')).read_text(),p)
                    win=await_title(display,p,original,exact=True)
                key(display,win,ord('n'));win=await_title(display,p,'Add note')
                key(display,win,0xff1b);win=await_title(display,p,original,exact=True)
                wide[mode]=[capture_window(display,win,root/(case+'-returned.png'))]
                assert wide[mode][0][1:]==(8200,390)
                key(display,win,0xff53);win=await_title(display,p,frame_title(3),'Paused')
                wide[mode].append(capture_window(display,win,root/(case+'-next.png')))
                key(display,win,ord('n'));await_title(display,p,'Add note');key(display,win,ord('x'))
                key(display,win,0xff0d);await_title(display,p,'Saved note-2');key(display,win,ord('q'));assert p.wait(timeout=5)==0
            notes=json.loads(project.with_name(project.name+'.notes.json').read_text())['notes']
            assert notes[0]['position']['sequence_time']==q(2,25)and notes[1]['position']['sequence_time']==q(3,25)
            assert all(n['position']['revision']['number']==139 and n['position']['layout']=='Portrait'for n in notes)
            log=(root/(case+'.log')).read_text();assert re.search(r'picture_frames=3(?: |$)',log),log[-2000:]
            if mode=='vulkan':assert 'fallback=review-ui'in log and'review_present full_composite_uploads=2'in log
        for index,state in enumerate(('returned','next')):
            assert wide['off'][index]==wide['vulkan'][index],state
            ui_results.append(dict(case='wide-'+state,width=8200,height=390,sha256=hashlib.sha256(wide['off'][index][0]).hexdigest(),exact=True,revision=139,frame=index+2))
        # Preload faults are confined to the production UI calls. Allocation
        # failures consume one byte; zero size stays deferred until released.
        for fault,event in [('Z','review_ui_zero'),('U','review_ui_surface_failed'),('R','review_ui_renderer_failed'),('B','review_ui_budget')]:
            case='ui-'+fault;project=root/(case+'-project.json');project.write_text(json.dumps(base))
            target=4 if fault=='Z'else 3
            ow,oh=(737,429)if fault in('U','R')else(711,415)
            oracle_env=dict(env,DISPLAY=name,SDL_AUDIO_DRIVER='dummy')
            with owned([str(cli),'edit','play',str(project),'--gpu','off','--pause-at','00:00:00'],root,oracle_env,case+'-oracle')as p:
                win=await_title(display,p,'Paused');resize(display,win,ow,oh,p)
                for n in range(1,target+1):key(display,win,0xff53);win=await_title(display,p,frame_title(n),'Paused')
                oracle=capture_window(display,win,root/(case+'-oracle.png'))
                key(display,win,ord('q'));assert p.wait(timeout=5)==0
            control=root/(case+'.control');control.write_text('0');trace=root/(case+'.trace')
            e=dict(env,DISPLAY=name,SDL_AUDIO_DRIVER='dummy',LD_PRELOAD=str(barrier),FREEJ_TEST_REVIEW_UI_FAULT=str(control),
                FREEJ_TEST_SCREEN_TRACE=str(trace),FREEJ_TEST_REVIEW_EVENT_TRACE='1')
            with owned([str(cli),'edit','play',str(project),'--gpu','vulkan','--pause-at','00:00:00','--timings'],root,e,case)as p:
                win=await_title(display,p,'Paused');resize(display,win,711,415,p)
                for n in(1,2):key(display,win,0xff53);win=await_title(display,p,frame_title(n),'Paused')
                original=display.window_title(win);control.write_text(fault)
                if fault in('U','R'):
                    display.x.XMoveResizeWindow(display.ptr,win,0,0,737,429);display.x.XSync(C.c_void_p(display.ptr),0)
                else:key(display,win,0xff09)
                until(lambda:any(r['event']==event for r in rows(trace)),p)
                if fault=='Z':
                    acknowledged(display,win,p,trace,0xff53,1073741903)
                    acknowledged(display,win,p,trace,ord('n'),ord('n'))
                    assert display.window_title(win)==original and not project.with_name(project.name+'.notes.json').exists()
                    control.write_text('0');key(display,win,0xff09);win=await_title(display,p,frame_title(3),'Paused')
                    target=4
                else:
                    until(lambda:'fallback=review-ui'in(root/(case+'.log')).read_text(),p)
                    win=await_title(display,p,original,exact=True)
                    key(display,win,ord('n'));win=await_title(display,p,'Add note');key(display,win,0xff1b)
                    win=await_title(display,p,original,exact=True);target=3
                key(display,win,0xff53);win=await_title(display,p,frame_title(target),'Paused')
                path=root/(case+'-recovered.png')
                record=await_marker(display,p,win,oracle,(12,oh-72+31,260,12),path)
                markers_seen.append(dict(capture=path.name,**record));(root/'markers.json').write_text(json.dumps(markers_seen,indent=2))
                capture_window(display,win,path)
                key(display,win,ord('n'));await_title(display,p,'Add note');key(display,win,ord('u'))
                key(display,win,0xff0d);await_title(display,p,'Saved note-1');key(display,win,ord('q'));assert p.wait(timeout=5)==0
            position=json.loads(project.with_name(project.name+'.notes.json').read_text())['notes'][0]['position']
            assert position['sequence_time']==q(target,25)and position['revision']['number']==137
            log=(root/(case+'.log')).read_text();assert re.search(r'picture_frames='+str(target+1)+r'(?: |$)',log),log[-2000:]
            if fault=='Z':assert 'fallback='not in log
            ui_results.append(dict(case=case,event=event,revision=137,frame=target,decoded=target+1,position=position))
        (root/'ui-fallback.json').write_text(json.dumps(ui_results,indent=2))
        # A tighter cap uses the same full CPU canvas. The default admits
        # this UHD canvas once the held HD slots can retire and be evicted.
        budget=[];reference=None
        for mode,limit in (('off',63),('vulkan',63),('vulkan',None)):
            default_vulkan=mode=='vulkan' and limit is None
            case='budget-vulkan-default' if default_vulkan else 'budget-'+mode
            project=root/(case+'-project.json');doc=copy.deepcopy(base)
            doc['layouts'][0]['canvas']=dict(width=720,height=480)
            doc['clips'][0]['transform']['controls']=dict(x=dict(value=23,interpolation='hold',keys=[]))
            project.write_text(json.dumps(doc));control=root/(case+'.control');control.write_text('0')
            trace=root/(case+'.trace');pixels=root/(case+'.argb')
            e=playback_environment(name,root/(case+'.pcm'))
            e.update(env,DISPLAY=name,LD_PRELOAD=str(barrier),FREEJ_TEST_REVIEW_EVENT_TRACE='1',
                FREEJ_TEST_REVIEW_CONTROL=str(control),FREEJ_TEST_SCREEN_TRACE=str(trace),
                FREEJ_TEST_SCREEN_TEXTURE=str(pixels),FREEJ_TEST_SCREEN_WIDTH='3840',FREEJ_TEST_SCREEN_HEIGHT='2160')
            if limit is None:e.pop('FREEJ_EDITOR_GPU_BUDGET_MIB',None)
            else:e['FREEJ_EDITOR_GPU_BUDGET_MIB']=str(limit)
            executable=driver if mode=='vulkan'else cli
            with owned([str(executable),'edit','play',str(project),'--gpu',mode,'--pause-at','00:00:00','--timings'],root,e,case)as p:
                win=await_title(display,p,'Paused');resize(display,win,711,415,p)
                key(display,win,0xff53);await_title(display,p,frame_title(1),'Paused')
                def presentations():return sum(entry['event']=='gpu_presentation' for entry in rows(trace))
                initial_presents=presentations()
                try:
                    if mode=='vulkan':control.write_text('H')
                    for n in (2,3):key(display,win,0xff53);await_title(display,p,frame_title(n),'Paused')
                    if mode=='vulkan':until(lambda:any(x['event']=='gpu_fence_held'for x in rows(trace)),p)
                    if default_vulkan:until(lambda:presentations()>=initial_presents+2,p)
                    doc['revision']=141;doc['layouts'][0]['canvas']=dict(width=3840,height=2160)
                    doc['clips'][0]['transform']['controls']['x']['value']=69
                    project.write_text(json.dumps(doc))
                    if default_vulkan:
                        before_reload=presentations()
                        acknowledged(display,win,p,trace,ord('r'),ord('r'))
                        # The next event is observed only after reload returns.
                        acknowledged(display,win,p,trace,ord('x'),ord('x'))
                        assert presentations()==before_reload
                        assert 'Reloaded revision 141' not in display.window_title(win)
                finally:
                    control.write_text('0')
                if not default_vulkan:key(display,win,ord('r'))
                win=await_title(display,p,'Reloaded revision 141',frame_title(3),'Paused')
                if default_vulkan:until(lambda:presentations()>before_reload,p)
                capture_window(display,win,root/(case+'-recovered.png'))
                key(display,win,ord('n'));await_title(display,p,'Add note');key(display,win,ord('b'));key(display,win,0xff0d);await_title(display,p,'Saved note-1')
                key(display,win,ord('q'));assert p.wait(timeout=5)==0
            pos=json.loads(project.with_name(project.name+'.notes.json').read_text())['notes'][0]['position']
            assert pos['revision']['number']==141 and pos['sequence_time']==q(3,25) and pos['layout']=='Review',pos
            log=(root/(case+'.log')).read_text();decoded=re.search(r'picture_frames=(\d+)',log)
            # picture_frames counts decoder outputs, including the preceding
            # random-access picture used by the fresh reader at reload frame3.
            assert decoded and decoded[1]=='6',log[-2000:]
            record=dict(mode=mode,width=3840,height=2160,revision=141,frame=3,decoded=6)
            if default_vulkan:
                match=re.search(r'canvas_peak_bytes=(\d+) canvas_budget_bytes=(\d+)',log)
                assert match and 2*3840*2160*4<=int(match[1])<=int(match[2])==64*1024*1024,log[-2000:]
                assert 'fallback=' not in log and 'review_present full_composite_uploads=0' in log,log[-2000:]
                assert not pixels.exists()
                record.update(held=True,peak_bytes=int(match[1]),budget_bytes=int(match[2]),
                              presents_before_reload=before_reload,presents_after_reload=presentations())
            else:
                raw=pixels.read_bytes();assert len(raw)==3840*2160*4
                if reference is None:reference=raw
                else:assert raw==reference,'budget fallback differs from independent full-size CPU canvas'
                packed=pixels.with_suffix('.argb.gz');packed.write_bytes(gzip.compress(raw,mtime=0));assert gzip.decompress(packed.read_bytes())==raw;pixels.unlink()
                if mode=='vulkan':
                    assert 'fallback=editor-byte-budget' in log and 'review_present full_composite_uploads=1' in log,log[-2000:]
                record.update(budget_bytes=limit*1024*1024,bytes=len(raw),sha256=hashlib.sha256(raw).hexdigest(),
                              compressed=str(packed),compressedSha256=hashlib.sha256(packed.read_bytes()).hexdigest())
            budget.append(record)
        (root/'budget.json').write_text(json.dumps(budget,indent=2))
        # The wrapped executable has the production main, graph and controller.
        # Faults affect real SDL commands; no application-only switches exist.
        for fault in ('F','W','D','H','stop-H'):
            case='fault-'+fault;project=root/(case+'-project.json');project.write_text(json.dumps(base))
            control=root/(case+'.control');control.write_text('0');trace=root/(case+'.trace')
            e=playback_environment(name,root/(case+'.pcm'));e.update(env,DISPLAY=name,FREEJ_TEST_REVIEW_CONTROL=str(control),FREEJ_TEST_SCREEN_TRACE=str(trace))
            e.update(LD_PRELOAD=str(barrier),FREEJ_TEST_REVIEW_EVENT_TRACE='1')
            command=[str(driver),'edit','play',str(project),'--gpu','vulkan','--pause-at','00:00:00','--timings']
            def set_fault(value):
                replacement=control.with_suffix('.next')
                replacement.write_text(value)
                replacement.replace(control)
            with owned(command,root,e,case) as p:
                win=await_title(display,p,'Paused');key(display,win,0xff53);await_title(display,p,frame_title(1),'Paused')
                if fault=='stop-H':
                    set_fault('H');key(display,win,0xff53)
                    until(lambda:any(x['event']=='gpu_fence_held'for x in rows(trace)),p)
                    began=time.monotonic();key(display,win,ord('q'));assert p.wait(timeout=2)==0 and time.monotonic()-began<2
                    continue
                set_fault(fault)
                key(display,win,0xff53)
                event=dict(F='gpu_submit_failed',W='gpu_window_loss',D='gpu_deferred',H='gpu_fence_held')[fault]
                until(lambda:any(x['event']==event for x in rows(trace)),p)
                if fault in ('F','W'):
                    until(lambda:'fallback=review-submit'in(root/(case+'.log')).read_text(),p)
                    win=await_title(display,p,frame_title(2),'Paused')
                    set_fault('0')
                    if fault=='W':
                        events=[entry['event'] for entry in rows(trace)]
                        assert 'gpu_composition_submitted' in events[:events.index('gpu_window_loss')],events
                    key(display,win,0xff53);await_title(display,p,frame_title(3),'Paused')
                elif fault=='D':
                    sidecar=project.with_name(project.name+'.notes.json')
                    try:
                        assert frame_title(1)in display.window_title(win)
                        acknowledged(display,win,p,trace,ord('n'),ord('n'))
                        acknowledged(display,win,p,trace,0xff0d,13)
                        assert not sidecar.exists(),'invisible note saved'
                        acknowledged(display,win,p,trace,ord('a'),ord('a'))
                        acknowledged(display,win,p,trace,0xff0d,13)
                        assert not sidecar.exists(),'invisible approval saved'
                    finally:
                        set_fault('0')
                    # Preserve the admitted pending frame without another decode.
                    key(display,win,0xff09);win=await_title(display,p,frame_title(2),'Paused')
                    assert 'Confirm approval' not in display.window_title(win),'invisible frame opened approval'

                    # Open the dialog on a visible frame, then defer its redraw.
                    acknowledged(display,win,p,trace,ord('a'),ord('a'))
                    await_title(display,p,'Confirm approval')
                    deferred=sum(x['event']=='gpu_deferred'for x in rows(trace))
                    approval_titles=sum(x['event']=='review_approval_title'for x in rows(trace))
                    try:
                        set_fault('D')
                        acknowledged(display,win,p,trace,0xff09,9)
                        until(lambda:sum(x['event']=='gpu_deferred'for x in rows(trace))>deferred,p)
                        # Two Tab presses leave Confirm focused again.
                        acknowledged(display,win,p,trace,0xff09,9)
                        acknowledged(display,win,p,trace,0xff0d,13)
                        assert not sidecar.exists(),'deferred approval saved'
                    finally:
                        set_fault('0')
                    until(lambda:sum(x['event']=='review_approval_title'for x in rows(trace))>approval_titles,p)
                    await_title(display,p,'Confirm approval')
                    key(display,win,0xff1b);await_title(display,p,frame_title(2),'Paused')
                else:
                    await_title(display,p,frame_title(2),'Paused');key(display,win,0xff53);await_title(display,p,frame_title(3),'Paused');key(display,win,0xff53)
                    until(lambda:'deferred=clock-capacity'in(root/(case+'.log')).read_text(),p)
                    set_fault('0');await_title(display,p,frame_title(4),'Paused')
                capture_window(display,win,root/(case+'-recovered.png'))
                key(display,win,ord('q'));assert p.wait(timeout=5)==0
            assert not any(x['event']=='gpu_blocking_wait'for x in rows(trace))
            assert any(x['event']=='gpu_presentation'for x in rows(trace)),fault
        # A deferred first swapchain must keep audio paused. The release pipe
        # fences the first real GPU presentation, independently of UI drawing.
        case='startup-deferred';project=root/(case+'-project.json');project.write_text(json.dumps(base))
        control=root/(case+'.control');control.write_text('D');trace=root/(case+'.trace');pcm=root/(case+'.pcm')
        notify_read,notify_write=os.pipe();release_read,release_write=os.pipe()
        e=playback_environment(name,pcm);e.update(env,DISPLAY=name,LD_PRELOAD=str(barrier),FREEJ_TEST_SCREEN_TRACE=str(trace),
            FREEJ_TEST_REVIEW_CONTROL=str(control),FREEJ_TEST_PREPARATION_NOTIFY=str(notify_write),FREEJ_TEST_SCREEN_PRESENT_RELEASE=str(release_read),FREEJ_TEST_SCREEN_FRAME_LIMIT='0')
        try:
            with owned([str(driver),'edit','play',str(project),'--gpu','vulkan','--timings'],root,e,case,pass_fds=(notify_write,release_read))as p:
                until(lambda:any(x['event']=='gpu_deferred'for x in rows(trace)),p)
                assert not any(x['event']=='gpu_presentation'for x in rows(trace))
                assert not any(array('f',pcm.read_bytes()))
                control.write_text('0');messages=b''
                while b'V'not in messages:
                    assert select.select([notify_read],[],[],10)[0],'GPU presentation notice absent'
                    messages+=os.read(notify_read,32)
                assert sum(x['event']=='gpu_presentation'for x in rows(trace))==1
                assert not any(x['event']=='presentation'for x in rows(trace)),'UI surface mistaken for swapchain'
                assert not any(array('f',pcm.read_bytes()))
                os.write(release_write,b'G')
                win=await_title(display,p,'End',frame_title(49),timeout=15);key(display,win,ord('q'));assert p.wait(timeout=5)==0
        finally:
            for fd in (notify_read,notify_write,release_read,release_write):os.close(fd)
        for mode,executable in (('off',cli),('vulkan',driver),('failed',driver)):
            case='audio-'+mode;project=root/(case+'-project.json');project.write_text(json.dumps(base))
            control=root/(case+'.control');control.write_text('0');trace=root/(case+'.trace');pcm=root/(case+'.pcm')
            e=playback_environment(name,pcm);e.update(env,DISPLAY=name,FREEJ_TEST_REVIEW_CONTROL=str(control),FREEJ_TEST_SCREEN_TRACE=str(trace))
            actual='off'if mode=='off'else 'vulkan'
            with owned([str(executable),'edit','play',str(project),'--gpu',actual,'--pause-at','00:00:00','--timings'],root,e,case)as p:
                win=await_title(display,p,'Paused')
                if mode!='off':control.write_text('H')
                key(display,win,ord(' '))
                if mode!='off':
                    until(lambda:'dropped=clock-capacity'in(root/(case+'.log')).read_text(),p)
                    until(lambda:pcm.stat().st_size>1000000,p);control.write_text('F'if mode=='failed'else '0')
                win=await_title(display,p,'End',frame_title(49),timeout=15);key(display,win,ord('q'));assert p.wait(timeout=5)==0
            samples=array('f',pcm.read_bytes());first=next(i for i,v in enumerate(samples)if v)
            expected=array('f',(v/32768 for v in sound))
            assert samples[first:first+len(expected)]==expected,(case,len(samples),first,len(expected))
        (root/'positions.json').write_text(json.dumps(positions,indent=2))
    finally:display.x.XCloseDisplay(display.ptr)
print(f'PASS gpu-review-transport: {len(comparisons)} paired states, native fault barriers, bounded stop and exact stereo PCM')
