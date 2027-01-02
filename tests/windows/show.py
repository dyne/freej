"""Run the same show through each platform's real default freej -j path."""
import argparse
import atexit
import base64
import csv
import math
import hashlib
import json
import os
import shutil
from pathlib import Path
import struct
import subprocess
import tempfile
import zlib

def png(path, pixels, side=16):
    def chunk(kind, data):
        return struct.pack('>I',len(data))+kind+data+struct.pack('>I',zlib.crc32(kind+data))
    rows=b''.join(b'\0'+pixels[y*side*4:(y+1)*side*4] for y in range(side))
    path.write_bytes(b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR',struct.pack('>IIBBBBB',side,side,8,6,0,0,0))+
                    chunk(b'IDAT',zlib.compress(rows,9))+chunk(b'IEND',b''))

def check_frozen_still(freej, root, env):
    """Compare detached stills with the same live chain, including source alpha."""
    png(root/'still.png', bytes([80, 120, 160, 128, 200, 80, 20, 255])*128)
    setup = """
        let source = new ImageLayer("still.png");
        const grade = new Filter("builtin:brightness");
        source.add_filter(grade);
        grade.set_parameter(1, 0.25);
    """
    def render(name, code):
        script = root/(name+'.js')
        capture = root/(name+'.rgba')
        trace = root/(name+'.jsonl')
        script.write_text(setup + code, encoding='utf-8')
        subprocess.run([freej, '--frame-stats='+trace.name, '--gpu=off', '-j', script.name],
                       cwd=root, env=dict(env, FREEJ_SHOW_CAPTURE=str(capture)), check=True, timeout=15)
        frames = [json.loads(line) for line in trace.read_text().splitlines() if '"type":"frame"' in line]
        return capture.read_bytes(), sum(frame.get('cpu_filter_calls', 0) for frame in frames)

    live, calls = render('live-still', 'add_layer(source); source.start(); run(0); run(0);')
    assert len(live) == 2048 and calls == 2
    frozen, calls = render('frozen-still', """
        for (const t of [-1, NaN, Infinity, "1"]) {
            let rejected = false;
            try { source.freeze(t); } catch (e) { rejected = true; }
            if (!rejected) throw Error("invalid time");
        }
        const still = source.freeze(0);
        grade.set_parameter(1, 0.75);
        const changed = source.freeze(1);
        source = null;
        gc();
        add_layer(still); still.start(); run(0); run(0);
        still.stop(); add_layer(changed); changed.start(); run(0);
    """)
    assert calls == 2 and len(frozen) == 3072 and frozen[:2048] == live and frozen[2048:] != live[:1024]
    animated, calls = render('animated-still', """
        add_layer(source); source.start(); run(0);
        grade.set_parameter("BRIGHTNESS", 0.75); run(0);
    """)
    assert calls == 2 and animated == live[:1024] + frozen[2048:]

    setup = '''
        const image = new ImageLayer("still.png");
        image.add_filter(new Filter("BuIlTiN:SOBEL"));
    '''
    live, calls = render('live-edges', 'add_layer(image); image.start(); run(0); run(0);')
    assert calls == 2
    edges, calls = render('frozen-edges', '''
        const still = image.freeze(1.6);
        add_layer(still); still.start(); run(0); run(0);
    ''')
    assert calls == 1 and edges == live

    setup = 'const image = new ImageLayer("still.png");'
    native, calls = render('native-effects', """
        add_layer(image); image.start();
        image.add_filter(new Filter("NaTiVe:SoBeL")); run(0);
        const glow = new Filter("GLOW", {RaDiUs: 3, THRESHOLD: 40});
        image.add_filter(glow); run(0);
        glow.set_parameter("GaIn", 0); run(0);
        for (const bad of [{radius: 9}, {gain: -1}, {spread: 0.1}, {color: NaN}, {unknown: 1}, []]) {
            let rejected = false;
            try { new Filter("glow", bad); } catch (e) { rejected = true; }
            if (!rejected) throw Error("invalid glow");
        }
        for (const id of ["gpu:sobel", "gpu:brightness", "native:brightness", "frei0r:", "frei0r:builtin:sobel"]) {
            let rejected = false;
            try { new Filter(id); } catch (e) { rejected = true; }
            if (!rejected) throw Error("unexpected provider: " + id);
        }
    """)
    assert calls == 5 and native[:1024] == native[2048:] != native[1024:2048]
    saved, calls = render('native-frozen', """
        image.add_filter(new Filter("SOBEL"));
        const still = image.freeze(0);
        image.add_filter(new Filter("glow"));
        add_layer(still); still.start(); run(0); run(0);
    """)
    assert calls == 1 and saved == native[:1024]*2

    mixed, calls = render('mixed-effects', """
        image.add_filter(new Filter("sobel"));
        image.add_filter(new Filter("FrEi0R:BRIGHTNESS", {bRiGhTnEsS: 0.25}));
        let rejected = false;
        try { new Filter("glow", null, {radius: 3}); } catch (e) { rejected = true; }
        if (!rejected) throw Error("unexpected third argument");
        add_layer(image); image.start(); run(0);
    """)
    assert calls == 2
    reference, calls = render('mixed-reference', """
        image.add_filter(new Filter("native:sobel"));
        const still = image.freeze(0);
        const grade = new Filter("builtin:brightness");
        grade.set_parameter(1, 0.25);
        still.add_filter(grade);
        add_layer(still); still.start(); run(0);
    """)
    assert calls == 2 and mixed == reference

    png(root/'large.png', bytes(2048*2048*4), 2048)
    setup = ''
    render('freeze-limit', '''
        const image = new ImageLayer("large.png");
        for (let i=0; i<4; ++i) image.freeze(i);
        let rejected = false;
        try { image.freeze(4); } catch (e) { rejected = String(e).includes("64 MiB"); }
        if (!rejected) throw Error("snapshot limit");
        add_layer(image); image.start(); run(0);
    ''')


def save_report(report,root,scratch):
    text=json.dumps(report,indent=2,ensure_ascii=True)+'\n'
    (root/'results.json').write_text(text,encoding='utf-8')
    (scratch/'results.json').write_text(text,encoding='utf-8')

def main():
    p=argparse.ArgumentParser()
    p.add_argument('--freej',required=True)
    p.add_argument('--ffmpeg')
    p.add_argument('--reference-only',action='store_true',help='Use prepared fixtures; omit FFmpeg-generated audio cases')
    p.add_argument('--show',type=Path,help='Exercise the exact installed reference script')
    p.add_argument('--fixtures-dir',type=Path,help='Read separately prepared checksum-verified fixtures')
    p.add_argument('--plugin',type=Path)
    p.add_argument('--scratch',type=Path,required=True)
    p.add_argument('--platform',choices=['windows','linux'],required=True)
    p.add_argument('--backend',choices=['BUNDLE','DIRECTORY'],default='BUNDLE')
    a=p.parse_args()
    if a.backend=='BUNDLE' and a.plugin:
        p.error('BUNDLE reference must not stage a directory module')
    scratch=a.scratch.resolve();scratch.mkdir(parents=True,exist_ok=True)
    # Every invocation gets fresh media/capture paths. Earlier runs cannot
    # conceal filename decoding errors or supply missing fixtures.
    root=Path(tempfile.mkdtemp(prefix='run-',dir=scratch))
    freej=str(Path(a.freej).resolve())
    env={k:v for k,v in os.environ.items() if not k.startswith('FREEJ_TEST_')}
    env.update(SDL_VIDEO_DRIVER='dummy',SDL_AUDIO_DRIVER='dummy',SDL_VIDEODRIVER='dummy',SDL_AUDIODRIVER='dummy')
    # The Linux DIRECTORY profile uses its existing real user-plugin loader.
    # Stage the qualified native SDK module exactly as the replay tests do.
    if a.platform=='linux':
        (root/'home').mkdir()
        env['HOME']=str(root/'home')
    if a.plugin:
        plugins=root/'home'/'.freej'/'plugins';plugins.mkdir(parents=True)
        shutil.copyfile(a.plugin.resolve(),plugins/'brightness.so')
    prefix=[] if a.platform=='windows' else ['-s','16x16']
    fixture_hashes={}
    fixture_data=json.loads(Path(__file__).with_name('show-fixtures.json').read_text(encoding='utf-8'))
    for fixture in fixture_data['fixtures']:
        content=((a.fixtures_dir/fixture['name']).read_bytes() if a.fixtures_dir else
                 base64.b64decode(fixture['base64'],validate=True))
        assert hashlib.sha256(content).hexdigest()==fixture['sha256'],fixture['name']
        (root/fixture['name']).write_bytes(content)
        fixture_hashes[fixture['name']]=fixture['sha256']
    show=(a.show or Path(__file__).with_name('show.js')).read_bytes()
    (root/'show.js').write_bytes(show)
    frames=[];cases=[]
    report=dict(platform=a.platform,backend=a.backend,scratch=str(root),status='running',
                plugin_sha256=hashlib.sha256(a.plugin.read_bytes()).hexdigest() if a.plugin else None,
                script_sha256=hashlib.sha256(show).hexdigest(),fixtures=fixture_hashes,
                native_ticks_per_sample=3,frames=frames,cases=cases)
    def verify(condition,detail):
        if not condition:
            report.update(status='failed',failure=str(detail))
            save_report(report,root,scratch)
            raise AssertionError(detail)
    def persist_on_exit():
        if report['status']=='running':
            report.update(status='failed',failure='harness did not complete; see process and CTest logs')
        save_report(report,root,scratch)
    atexit.register(persist_on_exit)
    save_report(report,root,scratch)
    print(json.dumps(dict(backend=a.backend,script_sha256=report['script_sha256'],fixtures=fixture_hashes),ensure_ascii=True),flush=True)
    capture=root/'show.rgba';capture.write_bytes(b'')
    try:
        result=subprocess.run([freej,*prefix,'-j','show.js'],cwd=root,env=dict(env,FREEJ_SHOW_CAPTURE=str(capture)),
                              capture_output=True,timeout=45)
    except subprocess.TimeoutExpired as failure:
        (root/'show.log').write_bytes((failure.stdout or b'')+(failure.stderr or b''))
        verify(False,'main show exceeded its 45-second timeout')
    (root/'show.log').write_bytes(result.stdout+result.stderr)
    report['exit']=result.returncode
    valid_status=0 if a.platform=='windows' else 1
    verify(result.returncode==valid_status,(result.returncode,result.stderr.decode(errors='replace')))
    data=capture.read_bytes()
    report['capture_sha256']=hashlib.sha256(data).hexdigest()
    report['capture_bytes']=len(data)
    verify(len(data)==308*16*16*4,('expected 8 warmup ticks and 3 native ticks per sample',len(data)))
    for tick in range(100):
        alpha=math.floor(min(1,tick/50)*255+0.5)
        # Independently evaluate the pinned LUT: control .25+n/128 maps to
        # integer brightness -128+4*n, without floating point truncation ties.
        brightness=-128+4*min(tick,64)
        filtered=tuple((v*(256+brightness))>>8 if brightness<0 else
                       v+(((256-v)*brightness)>>8) for v in (192,128,64))
        color=tuple((v*alpha+b*(255-alpha)+127)//255 for v,b in zip(filtered,(40,80,120)))
        expected=bytearray()
        for y in range(16):
            for x in range(16):
                opacity=(0,128,255)[x%3] if tick>=75 else 0
                expected.extend((s*opacity+d*(255-opacity))//255 for s,d in zip((20,200,60),color))
                expected.append(255)
        native_tick=8+tick*3+2
        frame=data[native_tick*1024:(native_tick+1)*1024]
        deviations=[abs(x-y) for x,y in zip(frame,expected)]
        frames.append(dict(logical_frame=tick,native_tick=native_tick,time=tick*3/25,
            sha256=hashlib.sha256(frame).hexdigest(),max_error=max(deviations),
            actual_prefix=frame[:12].hex(),expected_prefix=expected[:12].hex()))
    report['max_pixel_error']=max(frame['max_error'] for frame in frames)
    failures=[frame for frame in frames if frame['max_error']>1]
    report['pixel_failures']=len(failures)
    save_report(report,root,scratch)
    print(json.dumps(dict(backend=a.backend,max_pixel_error=report['max_pixel_error'],pixel_failures=len(failures))),flush=True)
    verify(not failures,('stable checkpoint pixel mismatch',failures[0] if failures else None))
    negatives=({'syntax.js':'var broken = ;','unknown.js':'var l=new MovieLayer("base é.mkv"); add_layer(l); l.add_filter(new Filter("unknown-filter"));',
                'missing-media.js':'new MovieLayer("missing movie.mkv");'} if a.platform=='windows' else {})
    for name,source in negatives.items():
        (root/name).write_text(source,encoding='utf-8')
    negatives['missing-script.js']=''
    diagnostic_markers={'syntax.js':b'syntaxerror','unknown.js':b'filter',
                        'missing-media.js':b'missing movie.mkv','missing-script.js':b'missing-script.js'}
    for name in negatives:
        run=subprocess.run([freej,*prefix,'-j',name],cwd=root,env=env,capture_output=True,timeout=8)
        (root/(name+'.log')).write_bytes(run.stdout+run.stderr)
        # Preserve the established Linux missing-script status and diagnostics.
        # Its other recoverable script errors remain covered by existing tests.
        invalid_status=1 if a.platform=='windows' else 0
        verify(run.returncode==invalid_status and diagnostic_markers[name] in run.stderr.lower(),(name,run.returncode,run.stderr))
        if a.platform=='linux':
            verify(b"can't open js file 'missing-script.js'" in run.stderr.lower() and b'missing script, fatal error.' in run.stderr.lower(),run.stderr)
        cases.append(dict(case=name,exit=run.returncode))
    if a.platform=='windows':
        check_frozen_still(freej, root, env)
        for name,source in [('busy.js','while(true) {}'),('running.js','while(true) run(0);'),
                            ('long-run.js','run(3600);'),('backend.js','new CamLayer();')]:
            (root/name).write_text(source)
            run=subprocess.run([freej,'-j',name],cwd=root,env=dict(env,FREEJ_TEST_QUIT_MS='150'),capture_output=True,timeout=5)
            (root/(name+'.log')).write_bytes(run.stdout+run.stderr)
            assert run.returncode==(1 if name=='backend.js' else 0),(name,run.returncode,run.stderr)
            cases.append(dict(case=name,exit=run.returncode))
        # The show adapter uses the same production BASE queue as positional
        # playback: SECOND audio is discarded and early drain keeps advancing.
        for name,duration in ([] if a.reference_only else [('audio',1.0),('early-audio',0.18)]):
            sources=[]
            expected=None
            for which,tone in [('primary',440),('secondary',1000)]:
                count=round(48000*(duration if which=='primary' else 1))
                pcm=struct.pack('<'+'f'*count,*[0.125*math.sin(2*math.pi*tone*n/48000) for n in range(count)])
                raw=root/(name+'-'+which+'.f32');raw.write_bytes(pcm)
                video=root/(name+'-'+which+'.mkv')
                source=root/('base é.mkv' if which=='primary' else 'second 日本.mkv')
                encoded=subprocess.run([a.ffmpeg,'-v','error','-y','-i',str(source),'-f','f32le','-ar','48000','-ac','1',
                    '-i',str(raw),'-map','0:v','-map','1:a','-c:v','copy','-c:a','pcm_f32le',str(video)],capture_output=True,timeout=15)
                assert encoded.returncode==0,encoded.stderr
                sources.append(video.name)
                if which=='primary':expected=pcm
            script=root/(name+'.js')
            script.write_text('var a=new MovieLayer('+json.dumps(sources[0])+');var b=new MovieLayer('+json.dumps(sources[1])+');'
                'add_layer(a);add_layer(b);a.start();b.start();run(0.65);quit();')
            prefix_capture=root/name
            run=subprocess.run([freej,'-j',str(script)],cwd=root,env=dict(env,FREEJ_PLAYBACK_CAPTURE=str(prefix_capture)),
                               capture_output=True,timeout=8)
            (root/(name+'.log')).write_bytes(run.stdout+run.stderr)
            assert run.returncode==0,(name,run.returncode,run.stderr)
            actual=prefix_capture.with_suffix('.f32').read_bytes()
            assert actual and actual==expected[:len(actual)],(name,len(actual),len(expected))
            assert len(actual)==len(expected) if name=='early-audio' else len(actual)>=int(0.65*48000)*4,name
            rows=[{k:int(v) for k,v in row.items()} for row in csv.DictReader(prefix_capture.with_suffix('.csv').open())]
            assert rows and rows[-1]['clock_us']>=650000,(name,rows[-1] if rows else None)
            assert all(x['clock_us']<=y['clock_us'] for x,y in zip(rows,rows[1:])),name
            assert max(row['queued_bytes'] for row in rows)<=96000,name
            assert all(0<=row['clock_us']-row['base_us']<65000 for row in rows if row['base_us']>=0),name
            active=[row for row in rows if row['queued_bytes']>0]
            error=max(abs(row['clock_us']-(row['submitted_samples']-row['queued_bytes']//4)*1000000//48000) for row in active)
            assert error<25000,(name,'BASE audio clock mismatch',error)
            cases.append(dict(case=name,exit=run.returncode,pcm_sha256=hashlib.sha256(actual).hexdigest(),
                              pcm_bytes=len(actual),clock_us=rows[-1]['clock_us'],audio_clock_error_us=error,rows=len(rows)))
    report['status']='passed'
    save_report(report,root,scratch)
    print(json.dumps(dict(backend=report['backend'],script_sha256=report['script_sha256'],fixtures=fixture_hashes,
                         max_pixel_error=max(frame['max_error'] for frame in frames)),ensure_ascii=True))
    print(f'{a.platform}: same default -j show, 100 checked logical frame checkpoints, {len(cases)} error/close cases passed')

if __name__=='__main__':
    main()
