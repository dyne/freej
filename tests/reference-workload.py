"""Freeze local show inputs and executable provenance without copying private data.

This is an identity check, not a pixel oracle or a performance measurement.
Only explicitly supplied local executables are run, for GPU and capability identity.
"""
import argparse
import csv
import hashlib
import io
import json
from pathlib import Path
import re
import subprocess
import sys
from datetime import datetime, timezone
import zipfile


FILTER_ADAPTER = (b'const HostFilter = globalThis.Filter; globalThis.Filter = function(id){ '
                  b'return new HostFilter(id==="builtin:sobel" ? "sobel" : id); };\n')
ALPHA_ADAPTER = (b'const addNative = globalThis.add_layer; globalThis.add_layer = function(l) { '
                 b'const result=addNative(l); if(l instanceof VectorLayer) l.set_blit("SRCALPHA"); '
                 b'return result; };\n')
ADAPTERS = {'literal': b'', 'linux-id': FILTER_ADAPTER,
            'linux-srcalpha': ALPHA_ADAPTER + FILTER_ADAPTER}


def require(condition, message):
    if not condition:
        raise ValueError(message)


def digest(data):
    return hashlib.sha256(data).hexdigest()


def canonical(value):
    return json.dumps(value, sort_keys=True, separators=(',', ':'), ensure_ascii=True).encode()


def file_identity(path):
    path = Path(path).resolve(strict=True)
    require(path.is_file(), 'identity input must be a regular file')
    data = path.read_bytes()
    return {'path': str(path), 'bytes': len(data), 'sha256': digest(data)}


def command(args, cwd=None, include_stderr=False):
    result = subprocess.run(args, cwd=cwd, capture_output=True, timeout=30, check=False)
    require(result.returncode == 0, 'identity command failed: ' + args[0])
    return result.stdout + result.stderr if include_stderr else result.stdout


def source_identity(path):
    root = Path(path).resolve(strict=True)
    git = lambda *args: command(['git', '-C', str(root), *args])
    require(Path(git('rev-parse', '--show-toplevel').decode().strip()) == root,
            'source must be a repository root')
    # Reproduction: SHA256(canonical JSON of the tracked diff digest and sorted
    # untracked records). Git's binary diff is hashed as bytes, never copied.
    untracked = []
    for name in sorted(git('ls-files', '--others', '--exclude-standard', '-z').split(b'\0')):
        if name:
            relative = name.decode('utf-8')
            item = file_identity(root / relative)
            untracked.append({'path': relative, 'bytes': item['bytes'], 'sha256': item['sha256']})
    dirty = {'tracked_diff_sha256': digest(git('diff', '--binary', 'HEAD', '--')),
             'untracked': untracked}
    return {'path': str(root), 'head': git('rev-parse', 'HEAD').decode().strip(),
            'branch': git('branch', '--show-current').decode().strip(),
            'dirty_sha256': digest(canonical(dirty)), 'dirty': dirty}


def archive_identity(spec):
    item = file_identity(spec['path'])
    require(item['sha256'] == spec['sha256'], 'archive digest changed')
    with zipfile.ZipFile(item['path']) as archive:
        names = archive.namelist()
        require(len(names) == len(set(names)), 'duplicate archive member')
        require(all(not info.is_dir() for info in archive.infolist()), 'unexpected archive directory')
        members = []
        for name in sorted(names):
            data = archive.read(name)
            members.append({'name': name, 'bytes': len(data), 'sha256': digest(data)})
        script = archive.read(spec['script_member'])
        require(bool(script), 'empty archive script')
        reader = csv.DictReader(io.StringIO(archive.read(spec['cues_member']).decode('utf-8-sig')))
        # Record numeric cue ownership only; private descriptions stay in ZIP.
        cues = [{'seconds': row['seconds'], 'frame_60fps': int(row['frame_60fps'])}
                for row in reader]
        require(len(cues) > 1, 'incomplete cue list')
        times = [float(cue['seconds']) for cue in cues]
        require(times == sorted(set(times)) and times[0] == 0 and times[-1] == 10,
                'cue endpoints or ordering changed')
        require(all(abs(float(cue['seconds']) * 60 - cue['frame_60fps']) < 1e-8 for cue in cues),
                'cue frame does not match its clock')
    return dict(item, members=members, cues=cues), script


def script_identity(spec, original):
    item = file_identity(spec['path'])
    data = Path(item['path']).read_bytes()
    quality = spec['quality']
    require(quality in ('full-quality', 'reduced-play'), 'unknown quality class')
    require(bool(spec['origin']), 'missing script origin')
    suffix_matches = data.endswith(original)
    if quality == 'full-quality':
        require(spec['origin'] != 'launcher-play', 'reduced Play cannot be full quality')
        require(suffix_matches, 'original script byte suffix changed')
        adapter = ADAPTERS[spec['adapter']]
        prefix = data[:-len(original)]
        require(prefix.startswith(adapter), 'adapter changed')
        header = prefix[len(adapter):]
        match = re.fullmatch(rb'const fps=(30|60), live=0, showFps=0;\nconst luma=\[([0-9,]+)\];\n', header)
        require(match is not None, 'full quality requires the indexed, unreduced header')
        luma = [int(value) for value in match[2].split(b',')]
        require(len(luma) == 128 * 40 and all(0 <= value <= 255 for value in luma),
                'incomplete luminance input')
        clock = {'kind': 'indexed', 'fps': int(match[1]), 'live': 0, 'showFps': 0,
                 'duration_seconds': 10, 'endpoint': 'exclusive',
                 'frames': 10 * int(match[1]), 'luma_sha256': digest(bytes(luma))}
    else:
        require(spec['origin'] == 'launcher-play', 'reduced Play requires launcher origin')
        clock = {'kind': 'wall-clock/adaptive', 'fps': None, 'live': 1,
                 'reason': 'compatibility control; reduced quality, never a full-quality reference'}
    return dict(item, id=spec['id'], quality=quality, origin=spec['origin'],
                adapter=spec['adapter'], original_suffix=suffix_matches, clock=clock)


def executable_identity(spec):
    require(bool(spec['sdk_files']), 'missing SDK provenance')
    binary = file_identity(spec['path'])
    build_binary = file_identity(spec['build_binary'])
    require(binary['sha256'] == build_binary['sha256'], 'staged binary differs from declared build')
    cache = file_identity(Path(spec['build_dir']) / 'CMakeCache.txt')
    flags = {}
    for line in Path(cache['path']).read_text().splitlines():
        if line and not line.startswith(('#', '//')) and '=' in line and ':' in line.split('=', 1)[0]:
            key, value = line.split('=', 1)
            flags[key.split(':', 1)[0]] = value
    source = source_identity(spec['source'])
    require(Path(flags['CMAKE_HOME_DIRECTORY']).resolve() == Path(source['path']),
            'build cache belongs to another source')
    require(flags['CMAKE_BUILD_TYPE'] == 'Release' and flags['FREEJ_NATIVE_PROFILE'] == 'static',
            'reference requires static Release build')
    require(flags['FREEJ_FREI0R_BACKEND_RESOLVED'] == 'BUNDLE', 'reference requires bundled provider')
    gpu = command([binary['path'], '--gpu-info'], include_stderr=True).decode('utf-8', errors='strict').strip()
    require(bool(gpu), 'missing GPU identity')
    capabilities_bytes = command([binary['path'], 'edit', 'capabilities', '--json'])
    capabilities = json.loads(capabilities_bytes)
    require(capabilities['executable_sha256'] == binary['sha256'], 'CLI reported another executable identity')
    inventory = capabilities['frei0r_inventory']
    require(inventory['bundle'] is not None, 'CLI did not identify its bundled provider')
    sobel = [entry for entry in inventory['plugins'] if entry['canonical_id'] == 'sobel']
    require(len(sobel) == 1 and sobel[0]['registered'], 'bundled Sobel registration unavailable')
    sdk = [file_identity(path) for path in spec['sdk_files']]
    require(any(item['sha256'] == inventory['bundle']['archive_sha256'] for item in sdk),
            'SDK identity does not include the loaded bundle archive')
    return {'id': spec['id'], 'origin': spec['origin'], 'binary': binary,
            'build_binary': build_binary, 'source': source, 'cache': cache, 'flags': flags,
            'sdk': sdk, 'provider': {'bundle': inventory['bundle'], 'sobel': sobel[0],
                                    'capabilities_sha256': digest(capabilities_bytes)},
            'gpu_info': gpu, 'driver': {'value': None, 'reason': 'CPU-only build; no device run'},
            'embedded_revision': {'value': None, 'reason': 'no independent embedded commit attestation'}}


def collect(spec):
    require(spec['schema'] == 1, 'unsupported specification')
    brief = file_identity(spec['brief']['path'])
    require(brief['sha256'] == spec['brief']['sha256'], 'brief digest changed')
    archive, original = archive_identity(spec['archive'])
    scripts = [script_identity(script, original) for script in spec['scripts']]
    require(bool(scripts) and any(s['quality'] == 'full-quality' for s in scripts),
            'missing full-quality script')
    require(len({s['id'] for s in scripts}) == len(scripts), 'duplicate script identity')
    media = []
    for entry in spec['media']:
        require(entry['origin'] in ('synthetic', 'user-provided'), 'unknown media origin')
        item = file_identity(entry['path'])
        require(bool(entry['generator_files']), 'media origin needs generator/provenance files')
        media.append(dict(item, id=entry['id'], origin=entry['origin'],
                          generator_files=[file_identity(p) for p in entry['generator_files']]))
    require(bool(media), 'missing media identity')
    require(bool(spec['executables']), 'missing executable identity')
    executables = [executable_identity(entry) for entry in spec['executables']]
    require(len({entry['id'] for entry in executables}) == len(executables), 'duplicate executable identity')
    for name in ('native_windows', 'original_desktop', 'physical_gpu'):
        unknown = spec['unknowns'][name]
        require(unknown['value'] is None and bool(unknown['reason']), 'unknown identity needs a reason')
    return {'archive': archive, 'brief': brief, 'scripts': scripts, 'media': media,
            'executables': executables, 'unknowns': spec['unknowns']}


def create(spec):
    return {'schema': 1, 'observed_at': datetime.now(timezone.utc).isoformat(),
            'specification': spec, 'identity': collect(spec)}


def verify(manifest):
    require(manifest['schema'] == 1 and bool(manifest['observed_at']), 'incomplete manifest header')
    current = collect(manifest['specification'])
    require(current == manifest['identity'], 'manifest is incomplete or identity changed')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='command', required=True)
    record = commands.add_parser('record', help='record supplied local identities; never extracts the ZIP')
    record.add_argument('--spec', required=True, type=Path)
    record.add_argument('--output', required=True, type=Path)
    check = commands.add_parser('verify', help='reject incomplete or stale local evidence')
    check.add_argument('manifest', type=Path)
    args = parser.parse_args()
    try:
        if args.command == 'record':
            manifest = create(json.loads(args.spec.read_text()))
            args.output.write_text(json.dumps(manifest, indent=2, sort_keys=True) + '\n')
            print('recorded reference identity schema=1')
        else:
            verify(json.loads(args.manifest.read_text()))
            print('verified reference identity schema=1')
    except (ValueError, KeyError, TypeError, OSError, zipfile.BadZipFile, subprocess.SubprocessError) as error:
        # Avoid dumping script/media contents or command stderr into public logs.
        print('reference identity rejected: ' + str(error), file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
