"""Audit the selected public SDL/FFmpeg headers; no native handles or internals."""
import datetime,hashlib,json,os,re,shlex,shutil,subprocess,sys,tempfile
from pathlib import Path
compiler,sdl_dirs,ffmpeg_dirs,destination=sys.argv[1:]
destination=Path(destination);destination.mkdir(parents=True,exist_ok=True)
root=Path(tempfile.mkdtemp(prefix='public-api-',dir=destination))
records=[]
def includes(directories):
    return [flag for folder in directories.split(';') if folder for flag in ('-I',folder)]
def find(directories,name):
    # Ask this compiler, including its implicit multiarch/sysroot paths. A
    # pkg-config module can legitimately omit /usr/include from its cflags.
    argv=[compiler,'-std=c++20',*includes(directories),'-M','-MT','freej-sdk','-x','c++','-']
    start=datetime.datetime.now(datetime.timezone.utc).isoformat()
    result=subprocess.run(argv,cwd=root,input=('#include <'+name+'>\n').encode(),capture_output=True)
    log=result.stdout+result.stderr
    label='resolve-'+Path(name).name
    (root/(label+'.log')).write_bytes(log)
    records.append(dict(name=label,argv=argv,cwd=str(root),observedAt=start,
        completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),exit=result.returncode,
        sha256=hashlib.sha256(log).hexdigest(),expected='compiler-selected-header'))
    if result.returncode:raise RuntimeError('selected SDK header unavailable: '+name)
    dependencies=shlex.split(result.stdout.decode().replace('\\\n',''))
    candidates=[Path(p).resolve() for p in dependencies if p.endswith('/'+name)]
    if len(candidates)!=1 or not candidates[0].is_file():
        raise RuntimeError('selected SDK header identity unresolved: '+name)
    return candidates[0]
gpu=find(sdl_dirs,'SDL3/SDL_gpu.h')
ff=find(ffmpeg_dirs,'libavutil/hwcontext.h')
drm=ff.with_name('hwcontext_drm.h');vulkan=ff.with_name('hwcontext_vulkan.h')
def clean(p):return re.sub(r'/\*.*?\*/|//[^\n]*','',p.read_text(),flags=re.S)
text=clean(gpu)
functions=re.findall(r'extern SDL_DECLSPEC[^;]*?SDLCALL\s+(SDL_\w+)\s*\(',text,flags=re.S)
properties=re.findall(r'#define\s+(SDL_PROP_GPU_\w+)\s+"([^"]+)"',text)
info=re.search(r'typedef struct SDL_GPUTextureCreateInfo\s*\{(.*?)\}\s*SDL_GPUTextureCreateInfo;',text,re.S)
if not info:raise RuntimeError('selected public texture contract missing')
fields=re.findall(r'\b(\w+)\s*;',info.group(1))
expected={'type','format','usage','width','height','layer_count_or_depth','num_levels','sample_count','props'}
if set(fields)!=expected:raise RuntimeError('texture contract changed; import remains disabled pending review')
if any(re.search(r'import|external|semaphore',name,re.I) for name in functions):
    raise RuntimeError('new public interop API requires explicit compatibility review')
if not all(name in functions for name in ('SDL_CreateGPUTexture','SDL_UploadToGPUTexture',
        'SDL_SubmitGPUCommandBufferAndAcquireFence','SDL_WaitForGPUFences','SDL_GetGPUDeviceProperties')):
    raise RuntimeError('staging/fence API prerequisites missing')
for p,words in ((drm,('AVDRMFrameDescriptor','format_modifier','AVDRMObjectDescriptor')),
                (vulkan,('AVVulkanDeviceContext','AVVkFrame','sem_value','queue_family')),
                (ff,('av_hwframe_transfer_data','av_hwframe_map','AV_HWFRAME_MAP_DIRECT'))):
    if not all(word in p.read_text() for word in words):raise RuntimeError('FFmpeg external frame contract changed')
prefix=[compiler]
if shutil.which('ccache'):prefix.insert(0,shutil.which('ccache'))
prefix+=['-std=c++20',*includes(sdl_dirs)]
for name in ('client','SDL_GPUDevice','SDL_GPUTexture','SDL_GPUFence'):
    source=root/(name+'.cpp')
    body='auto texture=&SDL_CreateGPUTexture; auto upload=&SDL_UploadToGPUTexture;'
    if name!='client':body='int inaccessible_size=sizeof('+name+');'
    source.write_text('#include <SDL3/SDL_gpu.h>\n'+body+'\n')
    argv=prefix+['-c',str(source),'-o',str(root/(name+'.o'))]
    start=datetime.datetime.now(datetime.timezone.utc).isoformat()
    result=subprocess.run(argv,cwd=root,capture_output=True)
    log=result.stdout+result.stderr;(root/(name+'.log')).write_bytes(log)
    records.append(dict(name=name,argv=argv,cwd=str(root),observedAt=start,
        completedAt=datetime.datetime.now(datetime.timezone.utc).isoformat(),exit=result.returncode,
        sha256=hashlib.sha256(log).hexdigest(),expected='compile-success' if name=='client' else 'incomplete-type-error'))
    if name=='client':
        if result.returncode:raise RuntimeError('public staging client did not compile')
    elif result.returncode==0 or b'incomplete' not in log:
        raise RuntimeError('opaque public type negative control did not discriminate')
report=dict(headers=[dict(path=str(p),sha256=hashlib.sha256(p.read_bytes()).hexdigest()) for p in (gpu,ff,drm,vulkan)],
    compiler_environment={k:os.environ.get(k) for k in ('CPATH','CPLUS_INCLUDE_PATH','C_INCLUDE_PATH')},
    gpu_functions=functions,gpu_properties=properties,texture_fields=fields,commands=records,
    direct_import=False,reason='sdl-gpu-public-import-unavailable',
    missing=['external image/modifier import','external semaphore handoff','verified underlying device identity'],
    boundaries='FFmpeg owns raw device/frame handles; SDL public GPU types are opaque. No native handle casts or guessed import API.')
(root/'audit.json').write_text(json.dumps(report,indent=2)+'\n')
print('PASS selected public APIs: staging client +3 opaque-type negative controls; no public import contract; '+str(root))
