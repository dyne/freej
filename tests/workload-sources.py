"""Bind attribution to retained source bytes rather than a later checkout."""
from pathlib import Path
import hashlib
import subprocess

ENTRIES=[('src/script_thread.cpp','void request(', 'Linux queue wait/work and reply boundaries'),
  ('src/frei0r.cpp','bool Freior::dispatch(', 'Linux observed pack payload'),
  ('src/image_layer.cpp','ImageLayer::prepare_still(', 'Linux private still admission and result reuse before ordinary layer filtering'),
  ('src/engine/frame_storage.h','std::unique_ptr<StillFilterCache>', 'Still state behind the existing Layer frame-store owner; public class layouts unchanged'),
  ('src/engine/frame_storage.cpp','FrameStore::~FrameStore()', 'Private cache teardown and ordinary frame ownership'),
  ('src/engine/still_filter_cache.h','std::shared_ptr<Frame> prepare(', 'Bounded owned still result, cache-copy payload and LRU eviction'),
  ('src/engine/still_effect_audit.h','constexpr bool audited_still_archive(', 'Exact bundle artifact allowlist; no display-name purity inference'),
  ('src/filter_instance.cpp','FilterInstance::process_still_at(', 'Checked legacy-byte-lane dispatch scope on an eligible still cache miss'),
  ('src/layer.cpp','void *Layer::do_filters(', 'Ordinary Linux layer fallback selects indexed process_at or legacy process'),
  ('src/filter_instance.cpp','uint32_t *FilterInstance::process_at(', 'Linux indexed filter call scope'),
  ('src/filter_instance.cpp','uint32_t *FilterInstance::process_frames_at(', 'Shared Windows frame-filter entry point; not the Linux layer route'),
  ('src/engine/filter_chain.cpp','freej_mixer::Frame FilterChain::process(', 'Shared Windows filter layout/packing boundary'),
  ('src/cairo_layer.cpp','void *CairoLayer::feed()', 'Linux snapshot and straight-alpha conversion payload'),
  ('src/vector_painter.cpp','bool VectorPainter::apply(', 'Cairo command timed by the native raster/gradient scope, not a path count'),
  ('src/editor/render.cpp','observation::Phase writing(', 'One writer payload per indexed output'),
  ('src/windows/playback.cpp','void ShowHost::run(', 'Historical Windows live-step source; model applicability checked separately'),
  ('src/windows/drawing_js.cpp','bool draw(', 'Historical Windows scratch-preparation entry; source only'),
  ('src/windows/artwork.cpp','CairoSurface Drawing::copy()', 'Historical Windows copy implementation; no observed copy counter')]
PATHS=sorted({entry[0] for entry in ENTRIES})
MODEL_REFERENCE={
  'src/windows/playback.cpp':'703c37868fcc38524e356557b52ae05f699458198fd09f03890e57c205995df6',
  'src/windows/drawing_js.cpp':'ba03be7173be677157f3c8e2695846162322a3191f01e78e03e504f7e572a24e',
  'src/windows/artwork.cpp':'b6cf05233e2ad584ffb325d12c63717a85b3423ca74726a9224fee51f9d2d1d4'}


def require(condition,message):
    if not condition:raise ValueError(message)


def digest(data):return hashlib.sha256(data).hexdigest()


def capture(repo, destination, revision):
    """Called at matrix start. These bytes are captured source, not build attestation."""
    destination.mkdir(parents=True,exist_ok=False)
    files=[]
    for relative in PATHS:
        data=(repo/relative).read_bytes();snapshot=destination/relative
        snapshot.parent.mkdir(parents=True,exist_ok=True);snapshot.write_bytes(data)
        files.append(dict(relative_path=relative,snapshot=str(snapshot.resolve()),bytes=len(data),sha256=digest(data)))
    return dict(revision=revision,basis='matrix-start-source-snapshots',files=files,build_attestation=None)


def legacy_binding(matrix,witness):
    """Legacy evidence needs the digest-bound review's complete changed-file scope."""
    repo=Path(matrix['candidate']['path']).resolve();revision=matrix['candidate']['head']
    scope=witness.get('scope');files=witness.get('files')
    require(type(scope) is list and type(files) is list,'legacy matrix needs reviewed complete source scope or captured source snapshots')
    relative=[str(Path(f['path']).resolve().relative_to(repo)) for f in files]
    require(set(scope)==set(relative) and not any(p=='src' or p.startswith('src/') for p in scope),
            'legacy review does not establish unchanged production source')
    require(not any(f['path'].startswith('src/') for f in matrix['candidate']['dirty']['untracked']),
            'legacy observation has untracked production source')
    records=[]
    for path in PATHS:
        data=subprocess.check_output(['git','-C',str(repo),'show',revision+':'+path])
        records.append(dict(relative_path=path,repository=str(repo),revision=revision,
                            bytes=len(data),sha256=digest(data)))
    return dict(revision=revision,basis='reviewed-legacy-committed-source',files=records,build_attestation=None)


def binding(matrix,witness):
    value=witness.get('source_binding') or matrix.get('source_provenance')
    if value is None:value=legacy_binding(matrix,witness)
    require(value['revision']==matrix['candidate']['head'],'source binding revision differs from observation')
    require(sorted(r['relative_path'] for r in value['files'])==PATHS,'incomplete or duplicate source binding')
    if matrix.get('source_provenance') is not None:
        captured=matrix['source_provenance']
        records=lambda v:sorted((r['relative_path'],r['bytes'],r['sha256']) for r in v['files'])
        require(captured['revision']==value['revision'] and records(captured)==records(value),
                'source binding differs from matrix source capture')
    for record in value['files']:read(record)
    return value


def read(record):
    if 'snapshot' in record:
        data=Path(record['snapshot']).read_bytes()
    else:
        data=subprocess.check_output(['git','-C',record['repository'],'show',record['revision']+':'+record['relative_path']])
    require(len(data)==record['bytes'] and digest(data)==record['sha256'],'historical source identity changed: '+record['relative_path'])
    return data


def snapshot_binding(value,destination):
    """Make a newly prepared witness independent of the old source checkout."""
    destination.mkdir(parents=True,exist_ok=False);files=[]
    for record in value['files']:
        data=read(record);path=destination/record['relative_path']
        path.parent.mkdir(parents=True,exist_ok=True);path.write_bytes(data)
        files.append(dict(relative_path=record['relative_path'],snapshot=str(path.resolve()),bytes=len(data),sha256=digest(data)))
    return dict(revision=value['revision'],basis=value['basis'],files=files,build_attestation=None)


def describe(value,current_repo):
    records={record['relative_path']:record for record in value['files']};result=[];changed=[]
    for relative,needle,meaning in ENTRIES:
        record=records[relative];data=read(record)
        line=next((i for i,s in enumerate(data.decode().splitlines(),1) if needle in s),None)
        result.append(dict(relative_path=relative,revision=value['revision'],sha256=record['sha256'],
          bytes=len(data),line=line,meaning=meaning,origin='historical source binding',
          snapshot=record.get('snapshot'),repository=record.get('repository')))
    for relative,record in records.items():
        path=current_repo/relative
        if not path.is_file() or digest(path.read_bytes())!=record['sha256']:changed.append(relative)
    return result,dict(matches_observed_source=not changed,changed_paths=sorted(changed),
      scope='relevant production source only; tests/docs changes do not invalidate historical observations',
      models='historical source models, not claims about the current checkout')


def model_applicability(value):
    observed={r['relative_path']:r['sha256'] for r in value['files'] if r['relative_path'] in MODEL_REFERENCE}
    return dict(pacing=observed.get('src/windows/playback.cpp')==MODEL_REFERENCE['src/windows/playback.cpp'],
      copy=all(observed.get(p)==MODEL_REFERENCE[p] for p in ['src/windows/drawing_js.cpp','src/windows/artwork.cpp']),
      reference=MODEL_REFERENCE,observed=observed,
      scope='historical model fingerprints only; differing source does not inherit these implementation assumptions')
